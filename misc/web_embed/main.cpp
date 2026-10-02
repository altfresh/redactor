// redactor — a lightweight code editor.
// This is the real editor, running in your browser. Go ahead, type.
#include <SDL3/SDL.h>
#include "Editor.h"

int main(int argc, char* argv[]) {
    Editor editor;
    editor.init(argc, argv);

    while (editor.running()) {
        editor.processEvents();
        editor.render();
    }

    return 0;
}
