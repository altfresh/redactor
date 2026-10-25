// Test plugin for the WASM host imports (tests/test_wasm_runner.cpp).
//
// Build (see README.md next to this file):
//   rustc --target wasm32-unknown-unknown --crate-type cdylib -C opt-level=s \
//         -C panic=abort -o redactor_probe.wasm redactor_probe.rs
#![no_std]

#[link(wasm_import_module = "redactor")]
extern "C" {
    fn editor_get_line_count() -> i32;
    fn editor_get_line(line: i32, ptr: *mut u8, cap: i32) -> i32;
    fn editor_insert_text(line: i32, col: i32, ptr: *const u8, len: i32) -> i32;
    fn commands_notify_info(title: *const u8, title_len: i32, msg: *const u8, msg_len: i32);
    fn ui_new_column() -> i32;
    fn ui_new_text(ptr: *const u8, len: i32) -> i32;
    fn ui_new_markdown(ptr: *const u8, len: i32) -> i32;
    fn ui_new_button(id_ptr: *const u8, id_len: i32, label_ptr: *const u8, label_len: i32) -> i32;
    fn ui_add_child(parent: i32, child: i32) -> i32;
    fn ui_set_panel_root(handle: i32) -> i32;
    fn ui_show_modal(handle: i32, cb_ptr: *const u8, cb_len: i32) -> i32;
}

#[repr(C)]
struct Iovec {
    buf: *const u8,
    len: i32,
}

#[link(wasm_import_module = "wasi_snapshot_preview1")]
extern "C" {
    fn fd_write(fd: i32, iovs: *const Iovec, iovs_len: i32, nwritten: *mut i32) -> i32;
}

#[panic_handler]
fn panic(_: &core::panic::PanicInfo) -> ! {
    loop {}
}

static mut SCRATCH: [u8; 256] = [0; 256];

fn scratch() -> &'static mut [u8; 256] {
    unsafe { &mut *core::ptr::addr_of_mut!(SCRATCH) }
}

const HELLO: &[u8] = b"hello from wasm";

// Inserts the number of lines at the start of line 0.
#[no_mangle]
pub extern "C" fn insert_line_count() {
    let mut n = unsafe { editor_get_line_count() };
    let buf = scratch();
    let mut digits = [0u8; 12];
    let mut len = 0;
    loop {
        digits[len] = b'0' + (n % 10) as u8;
        len += 1;
        n /= 10;
        if n == 0 {
            break;
        }
    }
    for i in 0..len {
        buf[i] = digits[len - 1 - i];
    }
    unsafe { editor_insert_text(0, 0, buf.as_ptr(), len as i32) };
}

// Copies line 1 to the start of line 0.
#[no_mangle]
pub extern "C" fn copy_line_one_to_top() {
    let buf = scratch();
    let len = unsafe { editor_get_line(1, buf.as_mut_ptr(), buf.len() as i32) };
    if len > 0 {
        unsafe { editor_insert_text(0, 0, buf.as_ptr(), len) };
    }
}

// Shows a notification.
#[no_mangle]
pub extern "C" fn notify_hello() {
    let title = b"probe";
    unsafe { commands_notify_info(title.as_ptr(), title.len() as i32, HELLO.as_ptr(), HELLO.len() as i32) };
}

// Writes a line to stdout through WASI.
#[no_mangle]
pub extern "C" fn say_hello() {
    let iov = Iovec { buf: HELLO.as_ptr(), len: HELLO.len() as i32 };
    let mut written = 0;
    unsafe { fd_write(1, &iov, 1, &mut written) };
}

// Builds a column with a text label and markdown, and makes it the panel's root.
#[no_mangle]
pub extern "C" fn build_panel() {
    let label = b"Notes";
    let source = b"# Title\n\nBody with **bold**.";
    unsafe {
        let column = ui_new_column();
        let text = ui_new_text(label.as_ptr(), label.len() as i32);
        let md = ui_new_markdown(source.as_ptr(), source.len() as i32);
        ui_add_child(column, text);
        ui_add_child(column, md);
        ui_set_panel_root(column);
    }
}

// The host copies strings into this memory with redactor_alloc. It is a bump
// allocator that never frees: the probe lives only for a test.
const HEAP_SIZE: usize = 16384;
static mut HEAP: [u8; HEAP_SIZE] = [0; HEAP_SIZE];
static mut HEAP_TOP: usize = 0;

// Returns a pointer to size bytes, or 0 when the heap is full.
#[no_mangle]
pub extern "C" fn redactor_alloc(size: i32) -> i32 {
    unsafe {
        let top = HEAP_TOP;
        let size = size as usize;
        if top + size > HEAP_SIZE {
            return 0;
        }
        HEAP_TOP = top + size;
        (core::ptr::addr_of_mut!(HEAP) as *mut u8).add(top) as i32
    }
}

// Copies len bytes from src into buf at `at`, dropping what doesn't fit. Returns the new end.
unsafe fn append(buf: &mut [u8; 256], at: usize, src: *const u8, len: i32) -> usize {
    let n = (len as usize).min(buf.len() - at);
    core::ptr::copy_nonoverlapping(src, buf.as_mut_ptr().add(at), n);
    at + n
}

// Inserts "<panelId>:<eventId>" at the start of line 0.
#[no_mangle]
pub extern "C" fn on_panel_event(panel_ptr: *const u8, panel_len: i32, id_ptr: *const u8, id_len: i32) {
    let buf = scratch();
    let mut len = unsafe { append(buf, 0, panel_ptr, panel_len) };
    len = unsafe { append(buf, len, b":".as_ptr(), 1) };
    len = unsafe { append(buf, len, id_ptr, id_len) };
    unsafe { editor_insert_text(0, 0, buf.as_ptr(), len as i32) };
}

// Shows a modal with one "OK" button; its click calls on_modal_result.
#[no_mangle]
pub extern "C" fn open_modal() {
    let callback = b"on_modal_result";
    unsafe {
        let column = ui_new_column();
        let ok = ui_new_button(b"ok".as_ptr(), 2, b"OK".as_ptr(), 2);
        ui_add_child(column, ok);
        ui_show_modal(column, callback.as_ptr(), callback.len() as i32);
    }
}

// Inserts "<widgetId>|<label>" at the start of line 0.
#[no_mangle]
pub extern "C" fn on_modal_result(id_ptr: *const u8, id_len: i32, label_ptr: *const u8, label_len: i32) {
    let buf = scratch();
    let mut len = unsafe { append(buf, 0, id_ptr, id_len) };
    len = unsafe { append(buf, len, b"|".as_ptr(), 1) };
    len = unsafe { append(buf, len, label_ptr, label_len) };
    unsafe { editor_insert_text(0, 0, buf.as_ptr(), len as i32) };
}
