# Tutorial: Writing your first Umka Plugin

Redactor uses [Umka](https://github.com/vtereshkov/umka-lang) as its embedded scripting language. This tutorial will walk you through creating a simple plugin that takes the currently selected text in the editor and **reverses** it.

## Step 1: Create the Plugin Folder

Redactor looks for plugins in the `extensions/` directory next to where the editor was launched (usually your project root). 

Let's create a folder for our new plugin:
```bash
mkdir -p extensions/reverse-text
```

## Step 2: The Manifest (`plugin.toml`)

Every plugin needs a manifest file to tell Redactor what the plugin is called, who wrote it, and what commands it adds to the Command Palette.

Create `extensions/reverse-text/plugin.toml` and add the following:

```toml
[plugin]
name = "reverse-text"
version = "1.0.0"
description = "Reverses the currently selected text."
author = "You"
main = "main.um"

[[commands]]
id = "reverseText.run"
title = "Reverse Text: Run"
category = "Text Editing"
shortcut = "Ctrl+Shift+R"
entry = "reverseSelection"
```

Notice the `entry` field: it tells Redactor to call the `reverseSelection` function in our Umka script when the command is triggered.

## Step 3: The Umka Script (`main.um`)

Now let's write the actual logic. Create `extensions/reverse-text/main.um`:

```umka
import (
  "commands.um"
  "editor.um"
)

// A helper function to reverse a string in Umka
fn reverseString(s: str): str {
  result := ""
  for i := len(s) - 1; i >= 0; i-- {
    result += s[i]
  }
  return result
}

// This is the entry point defined in plugin.toml
// The asterisk (*) exports the function so Redactor can see it.
fn reverseSelection*() {
  if !editor::hasSelection() {
    commands::notifyWarning("Reverse Text", "Please select some text first!")
    return
  }
  
  // Read the selected text
  text := editor::getSelectionText()
  
  // Reverse it
  reversed := reverseString(text)
  
  // Replace the selection in the editor
  editor::replaceSelection(reversed)
  
  commands::notifyInfo("Reverse Text", "Text reversed successfully!")
}
```

### What's happening here?
1. We import `commands.um` to show notifications in the UI.
2. We import `editor.um` to interact with the text buffer.
3. We check if text is selected. If not, we show a warning and exit early.
4. We read, reverse, and replace the text. This action is automatically tracked by Redactor's Undo system!

## Step 4: Run It!

You don't need to restart Redactor! The editor polls the `extensions/` folder and automatically hot-reloads plugins when their files change.

1. Open Redactor.
2. Select some text in any file.
3. Press `Ctrl+Shift+R` (or open the Command Palette `Ctrl+Shift+P` and search for "Reverse Text").
4. Watch the text flip backwards!

## Next Steps

Congratulations, you've written your first Redactor plugin! 
- Check out the **[Umka Plugin API Reference](umka-api.md)** to see everything you can do (like building custom UI Modals).
- Check the Doctor panel if your plugin isn't working—compile errors will be logged there.
