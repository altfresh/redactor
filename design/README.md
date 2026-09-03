# Redactor IDE: Figma Design System & UI Component Library

Welcome to the **Redactor IDE Design System** specification and Figma asset pack. This directory contains all design tokens, SVG vector assets, and architectural guidelines required to build or maintain a production-grade Figma design file for Redactor.

---

## 📁 Directory Structure

```text
design/
├── tokens/
│   ├── tokens.json            # Unified W3C / Tokens Studio design tokens schema
│   ├── dark_theme.json        # Tokyo Night Dark theme color semantic mappings
│   └── light_theme.json       # Tokyo Night Light theme color semantic mappings
├── svg/
│   ├── activity_files.svg     # Explorer icon
│   ├── activity_search.svg    # Search icon
│   ├── activity_git.svg       # Source control icon
│   ├── activity_debug.svg     # Debugger DAP icon
│   └── activity_settings.svg  # Settings gear icon
└── README.md                  # This documentation and Figma setup guide
```

---

## 🚀 How to Import into Figma

### Method 1: Tokens Studio for Figma (Recommended)
1. In Figma, open or create a new design file.
2. Launch the **Tokens Studio for Figma** plugin (`Plugins -> Tokens Studio`).
3. Click **Settings / Tools** $\rightarrow$ **Load from JSON**.
4. Select or paste `design/tokens/tokens.json`.
5. Tokens Studio will automatically generate:
   - **Local Color Variables** (Surface, Backgrounds, Borders, Text, Syntax Scopes, Status)
   - **Local Typography Styles** (`Inter` UI scale and `JetBrains Mono` code scale)
   - **Local Spacing & Radii Variables**

### Method 2: Native Figma Variables
If importing natively into Figma Variables:
1. Open **Local Variables** in the right sidebar.
2. Create collections:
   - `Mode/Theme`: Modes `Dark` (default) and `Light`.
   - `Colors`: Map `bg/*`, `border/*`, `text/*`, `status/*`, `syntax/*` from `tokens.json`.
   - `Dimensions`: `spacing/xs` (4px), `spacing/sm` (8px), `spacing/md` (12px), `radius/sm` (4px), `radius/md` (6px).

---

## 🧩 Core Component Specifications

### 1. Activity Bar (`48px` Fixed Width)
- **Container**: Fixed width `48px`, Height `Fill`, Layout: Vertical Auto Layout, Alignment: Top Center, Padding `8px 0px`, Gap `12px`.
- **Item Component Variants**:
  - `State=Default`: Icon 20x20px, Color `text.muted` (`#787c99`), Background transparent.
  - `State=Hover`: Icon 20x20px, Color `text.primary` (`#c0caf5`), Background `bg.modal` (`#24283b`), Corner radius `6px`.
  - `State=Active`: Icon 20x20px, Color `accent.primary` (`#7aa2f7`), Left indicator bar `2px` solid `#7aa2f7`.
  - `Badge=True`: Red notification dot `8px` (`status.error` `#f7768e`) top-right.

### 2. Primary Sidebar (`280px` Default Width)
- **Container**: Width `280px` (Resizable `180px - 600px`), Background `bg.sidebar` (`#1f2335`), Border-Right `1px solid border.subtle`.
- **Sections**:
  - Header: Height `36px`, Uppercase title (`EXPLORER` / `DEBUG`), Action buttons (New File, Refresh, Collapse).
  - File Tree Item: Height `24px`, Indent `12px` per depth level, Icon (Folder/File), Filename, Modified badge.
  - DAP Debugger Panel: Collapsible accordions for **CALL STACK**, **BREAKPOINTS**, and **VARIABLES**.

### 3. Editor Tab Bar (`36px` Height)
- **Container**: Height `36px`, Layout: Horizontal Auto Layout, Background `bg.activityBar` (`#16161e`).
- **Tab Component Variants**:
  - `State=Active`: Background `bg.editor` (`#1a1b26`), Top accent border `2px solid accent.primary` (`#7aa2f7`), Text `text.primary`.
  - `State=Inactive`: Background `bg.tabInactive` (`#1f2335`), Right border `1px solid border.subtle`, Text `text.muted`.
  - `State=Dirty`: Small `6px` circle (`#7aa2f7`) replacing the tab close button.

### 4. Editor Canvas & Gutter
- **Gutter**: Width `56px`, Right-aligned line numbers in `JetBrains Mono 12px`, `#565f89`.
  - Breakpoint: Red circle `●` (`#f7768e`, 10px diameter) centered at line number.
  - Execution Pointer: Yellow triangle arrow `▶` (`#e0af68`).
- **Code Canvas**:
  - Font: `JetBrains Mono 14px`, Line height `21px` (`1.5x`).
  - Active Line Highlight: Background `bg.currentLine` (`#292e42`).
  - Cursor: `2px` width, Color `#7aa2f7`, Smooth pulse breathing animation.
  - Ghost Text: Italicized `text.ghost` (`#565f89`) with `[Tab to accept]` pill.

### 5. Floating Command Palette & AI Edit Modal (`540px` Width)
- **Container**: Width `540px`, Rounded corners `8px`, Shadow `boxShadow.modal`, Background `bg.modal` (`#24283b`), Border `1px solid border.active`.
- **Search Input**: Height `40px`, Placeholder `"Type a command or search..."`, Prefix `>`.
- **Diff Preview**: Green added background (`rgba(115, 218, 202, 0.15)`) and Red removed background (`rgba(247, 118, 142, 0.15)`).

---

## 🕹️ Interactive Prototype Connections

To make an interactive click-through demo in Figma:
1. **Activity Bar Switching**: Connect click on `Activity/Files`, `Activity/Debug`, `Activity/Git` to switch sidebar panels with Smart Animate (`200ms ease-out`).
2. **Tab Switching**: Connect tabs to swap active editor buffer frames.
3. **Command Palette**: Connect <kbd>Ctrl+Shift+P</kbd> hotkey trigger to open the floating modal overlay with background dimming.
4. **AI Edit Prompt**: Connect <kbd>Ctrl+I</kbd> to open the AI instruction bar, with Enter displaying the live diff preview and Ctrl+Enter applying changes.
