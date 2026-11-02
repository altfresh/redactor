// redactor-web: renders one web page off-screen with Servo, for Redactor's web tabs.
//
// Redactor starts it as
//
//     redactor-web --frame-file <path> --width <px> --height <px> [--scale <f>] [url]
//
// and talks to it with one JSON object per line: commands on stdin, events on
// stdout. Pixels do not go through the pipe. Each `frame` event says the frame
// file now holds a `width * height` RGBA image (top row first, no padding); the
// helper does not write the file again until Redactor answers `frame_done`, so
// Redactor never reads a half-written frame. Logs go to stderr.

use std::cell::{Cell, RefCell};
use std::fs::File;
use std::io::{BufRead, Write};
use std::os::unix::fs::FileExt;
use std::path::PathBuf;
use std::rc::Rc;
use std::str::FromStr;
use std::sync::mpsc::{Receiver, Sender, channel};

use dpi::PhysicalSize;
use euclid::Scale;
use serde::Deserialize;
use serde_json::json;
use servo::{
    Code, Cursor, DeviceIntPoint, DeviceIntRect, DeviceIntSize, DevicePoint, EventLoopWaker,
    InputEvent, Key, KeyState, KeyboardEvent, LoadStatus, Location, Modifiers, MouseButton,
    MouseButtonAction, MouseButtonEvent, MouseLeftViewportEvent, MouseMoveEvent, RenderingContext,
    ServoBuilder, SoftwareRenderingContext, WebView, WebViewBuilder, WebViewDelegate, WheelDelta,
    WheelEvent, WheelMode,
};

#[derive(Deserialize, Debug)]
#[serde(tag = "cmd", rename_all = "snake_case")]
enum Command {
    Load { url: String },
    Back,
    Forward,
    Reload,
    Resize { width: u32, height: u32, scale: f32 },
    MouseMove { x: f32, y: f32 },
    // button: 0 left, 1 middle, 2 right.
    MouseButton { x: f32, y: f32, button: u8, down: bool },
    MouseLeave,
    // Pixels; positive dy scrolls up (reveals content above), as SDL wheels report.
    Wheel { x: f32, y: f32, dx: f64, dy: f64 },
    // `key` is a DOM key value: one character ("a") or a named key ("Enter").
    Key {
        down: bool,
        key: String,
        #[serde(default)]
        code: String,
        #[serde(default)]
        mods: Mods,
    },
    // Typed text, sent as key presses of each character.
    Text { text: String },
    Focus { focused: bool },
    FrameDone,
    Quit,
}

#[derive(Deserialize, Debug, Default)]
struct Mods {
    #[serde(default)]
    ctrl: bool,
    #[serde(default)]
    shift: bool,
    #[serde(default)]
    alt: bool,
    #[serde(default)]
    meta: bool,
}

impl Mods {
    fn to_servo(&self) -> Modifiers {
        let mut m = Modifiers::empty();
        m.set(Modifiers::CONTROL, self.ctrl);
        m.set(Modifiers::SHIFT, self.shift);
        m.set(Modifiers::ALT, self.alt);
        m.set(Modifiers::META, self.meta);
        m
    }
}

// Everything the main loop waits on: a line from Redactor, or Servo asking to be spun.
enum Wake {
    Command(Command),
    Servo,
    StdinClosed,
}

#[derive(Clone)]
struct Waker(Sender<Wake>);
impl EventLoopWaker for Waker {
    fn clone_box(&self) -> Box<dyn EventLoopWaker> {
        Box::new(self.clone())
    }
    fn wake(&self) {
        let _ = self.0.send(Wake::Servo);
    }
}

fn emit(event: serde_json::Value) {
    let mut out = std::io::stdout().lock();
    let _ = writeln!(out, "{event}");
    let _ = out.flush();
}

#[derive(Default)]
struct Delegate {
    // Servo painted something Redactor has not been sent yet.
    dirty: Cell<bool>,
}

impl WebViewDelegate for Delegate {
    fn notify_new_frame_ready(&self, webview: WebView) {
        webview.paint();
        self.dirty.set(true);
    }
    fn notify_url_changed(&self, _: WebView, url: url::Url) {
        emit(json!({"ev": "url", "url": url.as_str()}));
    }
    fn notify_page_title_changed(&self, _: WebView, title: Option<String>) {
        emit(json!({"ev": "title", "title": title.unwrap_or_default()}));
    }
    fn notify_load_status_changed(&self, _: WebView, status: LoadStatus) {
        let status = match status {
            LoadStatus::Started => "started",
            LoadStatus::HeadParsed => "head_parsed",
            LoadStatus::Complete => "complete",
        };
        emit(json!({"ev": "load", "status": status}));
    }
    fn notify_history_changed(&self, _: WebView, entries: Vec<url::Url>, current: usize) {
        emit(json!({
            "ev": "history",
            "can_go_back": current > 0,
            "can_go_forward": current + 1 < entries.len(),
        }));
    }
    fn notify_cursor_changed(&self, _: WebView, cursor: Cursor) {
        let name = match cursor {
            Cursor::Pointer => "pointer",
            Cursor::Text | Cursor::VerticalText => "text",
            Cursor::Wait | Cursor::Progress => "wait",
            Cursor::Crosshair => "crosshair",
            Cursor::NotAllowed | Cursor::NoDrop => "not_allowed",
            Cursor::Move | Cursor::Grab | Cursor::Grabbing => "move",
            Cursor::EwResize | Cursor::EResize | Cursor::WResize | Cursor::ColResize => "ew_resize",
            Cursor::NsResize | Cursor::NResize | Cursor::SResize | Cursor::RowResize => "ns_resize",
            _ => "default",
        };
        emit(json!({"ev": "cursor", "cursor": name}));
    }
    fn notify_crashed(&self, _: WebView, reason: String, _: Option<String>) {
        emit(json!({"ev": "crashed", "reason": reason}));
    }
}

struct Args {
    frame_file: PathBuf,
    width: u32,
    height: u32,
    scale: f32,
    url: Option<String>,
}

fn parse_args() -> Result<Args, String> {
    let mut args = Args {
        frame_file: PathBuf::new(),
        width: 800,
        height: 600,
        scale: 1.0,
        url: None,
    };
    let mut it = std::env::args().skip(1);
    while let Some(arg) = it.next() {
        let mut value = |name: &str| it.next().ok_or(format!("{name} needs a value"));
        match arg.as_str() {
            "--frame-file" => args.frame_file = value("--frame-file")?.into(),
            "--width" => args.width = value("--width")?.parse().map_err(|e| format!("--width: {e}"))?,
            "--height" => args.height = value("--height")?.parse().map_err(|e| format!("--height: {e}"))?,
            "--scale" => args.scale = value("--scale")?.parse().map_err(|e| format!("--scale: {e}"))?,
            _ if !arg.starts_with('-') => args.url = Some(arg),
            _ => return Err(format!("unknown option {arg}")),
        }
    }
    if args.frame_file.as_os_str().is_empty() {
        return Err("--frame-file is required".into());
    }
    args.width = args.width.max(1);
    args.height = args.height.max(1);
    Ok(args)
}

fn read_commands(tx: Sender<Wake>) {
    for line in std::io::stdin().lock().lines() {
        let Ok(line) = line else { break };
        if line.trim().is_empty() {
            continue;
        }
        match serde_json::from_str::<Command>(&line) {
            Ok(cmd) => {
                if tx.send(Wake::Command(cmd)).is_err() {
                    return;
                }
            }
            Err(e) => eprintln!("redactor-web: bad command {line:?}: {e}"),
        }
    }
    let _ = tx.send(Wake::StdinClosed);
}

fn key_event(state: KeyState, key: Key, code: Code, mods: Modifiers) -> InputEvent {
    InputEvent::Keyboard(KeyboardEvent::new_without_event(
        state,
        key,
        code,
        Location::Standard,
        mods,
        false,
        false,
    ))
}

struct App {
    ctx: Rc<SoftwareRenderingContext>,
    webview: WebView,
    delegate: Rc<Delegate>,
    frame_file: File,
    size: Cell<(u32, u32)>,
    // A frame was sent and Redactor has not said `frame_done` yet.
    in_flight: Cell<bool>,
    frame_seq: Cell<u64>,
    quit: Cell<bool>,
}

impl App {
    fn handle(&self, cmd: Command) {
        let wv = &self.webview;
        match cmd {
            Command::Load { url } => match url::Url::parse(&url) {
                Ok(url) => wv.load(url),
                Err(e) => emit(json!({"ev": "error", "message": format!("bad url {url}: {e}")})),
            },
            Command::Back => {
                if wv.can_go_back() {
                    wv.go_back(1);
                }
            }
            Command::Forward => {
                wv.go_forward(1);
            }
            Command::Reload => wv.reload(),
            Command::Resize { width, height, scale } => {
                let (width, height) = (width.max(1), height.max(1));
                if (width, height) != self.size.get() {
                    self.size.set((width, height));
                    wv.resize(PhysicalSize { width, height });
                }
                wv.set_hidpi_scale_factor(Scale::new(scale.max(0.25)));
            }
            Command::MouseMove { x, y } => {
                wv.notify_input_event(InputEvent::MouseMove(MouseMoveEvent::new(
                    DevicePoint::new(x, y).into(),
                )));
            }
            Command::MouseButton { x, y, button, down } => {
                let button = match button {
                    1 => MouseButton::Auxiliary,
                    2 => MouseButton::Secondary,
                    _ => MouseButton::Primary,
                };
                let action = if down { MouseButtonAction::Down } else { MouseButtonAction::Up };
                wv.notify_input_event(InputEvent::MouseButton(MouseButtonEvent::new(
                    action,
                    button,
                    DevicePoint::new(x, y).into(),
                )));
            }
            Command::MouseLeave => {
                wv.notify_input_event(InputEvent::MouseLeftViewport(
                    MouseLeftViewportEvent::default(),
                ));
            }
            Command::Wheel { x, y, dx, dy } => {
                let delta = WheelDelta { x: dx, y: dy, z: 0.0, mode: WheelMode::DeltaPixel };
                wv.notify_input_event(InputEvent::Wheel(WheelEvent::new(
                    delta,
                    DevicePoint::new(x, y).into(),
                )));
            }
            Command::Key { down, key, code, mods } => {
                let Ok(parsed) = Key::from_str(&key) else {
                    eprintln!("redactor-web: unknown key {key:?}");
                    return;
                };
                let code = Code::from_str(&code).unwrap_or(Code::Unidentified);
                let state = if down { KeyState::Down } else { KeyState::Up };
                wv.notify_input_event(key_event(state, parsed, code, mods.to_servo()));
            }
            Command::Text { text } => {
                for ch in text.chars() {
                    let key = Key::Character(ch.to_string());
                    let mods = Modifiers::empty();
                    wv.notify_input_event(key_event(KeyState::Down, key.clone(), Code::Unidentified, mods));
                    wv.notify_input_event(key_event(KeyState::Up, key, Code::Unidentified, mods));
                }
            }
            Command::Focus { focused } => wv.set_focused(focused),
            Command::FrameDone => self.in_flight.set(false),
            Command::Quit => self.quit.set(true),
        }
    }

    // Copies the latest paint into the frame file and tells Redactor, at most one frame in flight.
    fn send_frame_if_ready(&self) {
        if self.in_flight.get() || !self.delegate.dirty.get() {
            return;
        }
        let (w, h) = self.size.get();
        let rect = DeviceIntRect::from_origin_and_size(
            DeviceIntPoint::new(0, 0),
            DeviceIntSize::new(w as i32, h as i32),
        );
        let Some(image) = self.ctx.read_to_image(rect) else { return };
        let (w, h) = image.dimensions();
        if let Err(e) = self.frame_file.write_all_at(image.as_raw(), 0) {
            emit(json!({"ev": "error", "message": format!("writing frame file: {e}")}));
            return;
        }
        self.delegate.dirty.set(false);
        self.in_flight.set(true);
        self.frame_seq.set(self.frame_seq.get() + 1);
        emit(json!({"ev": "frame", "width": w, "height": h, "seq": self.frame_seq.get()}));
    }
}

fn main() {
    let args = match parse_args() {
        Ok(args) => args,
        Err(e) => {
            eprintln!("redactor-web: {e}");
            std::process::exit(2);
        }
    };
    let frame_file = match File::options().read(true).write(true).create(true).truncate(true).open(&args.frame_file) {
        Ok(f) => f,
        Err(e) => {
            eprintln!("redactor-web: cannot open {}: {e}", args.frame_file.display());
            std::process::exit(1);
        }
    };

    let (tx, rx): (Sender<Wake>, Receiver<Wake>) = channel();
    {
        let tx = tx.clone();
        std::thread::spawn(move || read_commands(tx));
    }

    let size = PhysicalSize { width: args.width, height: args.height };
    let ctx = Rc::new(SoftwareRenderingContext::new(size).expect("software rendering context"));
    ctx.make_current().expect("make rendering context current");
    let servo = ServoBuilder::default().event_loop_waker(Box::new(Waker(tx))).build();

    let delegate = Rc::new(Delegate::default());
    let mut builder = WebViewBuilder::new(&servo, ctx.clone())
        .delegate(delegate.clone())
        .hidpi_scale_factor(Scale::new(args.scale.max(0.25)));
    if let Some(url) = args.url.as_deref().and_then(|u| url::Url::parse(u).ok()) {
        builder = builder.url(url);
    }
    let webview = builder.build();
    webview.set_focused(true);

    let app = App {
        ctx,
        webview,
        delegate,
        frame_file,
        size: Cell::new((args.width, args.height)),
        in_flight: Cell::new(false),
        frame_seq: Cell::new(0),
        quit: Cell::new(false),
    };
    emit(json!({"ev": "ready"}));

    let pending: RefCell<Vec<Command>> = RefCell::new(Vec::new());
    while !app.quit.get() {
        // Block until there is something to do, then take everything that queued up.
        let Ok(first) = rx.recv() else { break };
        let mut stdin_closed = false;
        for wake in std::iter::once(first).chain(rx.try_iter()) {
            match wake {
                Wake::Command(cmd) => pending.borrow_mut().push(cmd),
                Wake::Servo => {}
                Wake::StdinClosed => stdin_closed = true,
            }
        }
        for cmd in pending.borrow_mut().drain(..) {
            app.handle(cmd);
        }
        servo.spin_event_loop();
        app.send_frame_if_ready();
        if stdin_closed {
            break;
        }
    }
    drop(app);
    drop(servo);
}
