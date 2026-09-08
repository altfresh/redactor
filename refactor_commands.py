#!/usr/bin/env python3
"""
Script to refactor RegisterBuiltinCommands.cpp from Redactor to RedactorApp/RedactorWindow
"""

import re
import sys

def refactor_register_builtin_commands(content):
    """Refactor the RegisterBuiltinCommands.cpp file"""

    # 1. Update the function signature
    content = re.sub(
        r'void RegisterBuiltinCommands\(Redactor &redactor\)',
        'void RegisterBuiltinCommands(RedactorApp &app)',
        content
    )

    # 2. Update the initial reference to commands registry
    content = re.sub(
        r'auto &reg = redactor\.commands;',
        'auto &reg = app.commands;',
        content
    )

    # 3. Update forward declarations to use RedactorWindow
    forward_decls = [
        'OpenFile', 'SaveFile', 'SaveFileDialog', 'OpenFolderDialog', 'CloseTab'
    ]
    for func in forward_decls:
        content = re.sub(
            rf'static void {func}\(Redactor &redactor',
            f'static void {func}(RedactorWindow &window',
            content
        )

    # 4. In command lambdas, replace ctx.redactor with ctx.window->
    # This is the most complex transformation

    # Pattern: ctx.redactor.something -> ctx.window->something
    # But we need to be careful about different access patterns:
    # - ctx.redactor.member -> ctx.window->member
    # - ctx.redactor.method() -> ctx.window->method()

    # Replace all ctx.redactor. with ctx.window->
    content = re.sub(r'ctx\.redactor\.', 'ctx.window->', content)

    # 5. Fix the helper function calls - this needs to happen AFTER step 4
    # After step 4, we have things like:
    #   OpenFile(ctx.window->, "")  - need to fix to OpenFile(*ctx.window, "")
    # But we might also still have:
    #   OpenFile(ctx.redactor, "") - need to fix to OpenFile(*ctx.window, "")

    # First handle any remaining ctx.redactor in function calls
    for func in ['OpenFile', 'SaveFile', 'SaveFileDialog', 'OpenFolderDialog', 'CloseTab']:
        # Fix: FunctionName(ctx.redactor -> FunctionName(*ctx.window
        content = re.sub(
            rf'{func}\(ctx\.redactor\b',
            f'{func}(*ctx.window',
            content
        )
        # Fix: FunctionName(ctx.window-> -> FunctionName(*ctx.window
        content = re.sub(
            rf'{func}\(ctx\.window->,',
            f'{func}(*ctx.window,',
            content
        )

    # 6. Fix cases where we need to access app instead of window
    # Things that are in app, not window:
    app_members = ['commands', 'editor_controller', 'config', 'lsp_service',
                   'job_pool', 'dap', 'llm_service', 'claude_bridge', 'ext_registry']

    for member in app_members:
        # ctx.window->member -> ctx.window->app->member
        content = re.sub(
            rf'ctx\.window->{member}\b',
            f'ctx.window->app->{member}',
            content
        )

    # 7. Update include from Redactor.hpp to RedactorApp.hpp and RedactorWindow.hpp
    content = re.sub(
        r'#include "Redactor\.hpp"',
        '#include "RedactorApp.hpp"\n#include "RedactorWindow.hpp"',
        content
    )

    return content

def main():
    input_file = '/home/matej/dev/redactor/src/Redactor/RegisterBuiltinCommands.cpp'
    output_file = '/home/matej/dev/redactor/src/Redactor/RegisterBuiltinCommands.cpp.new'

    try:
        with open(input_file, 'r') as f:
            content = f.read()

        refactored = refactor_register_builtin_commands(content)

        with open(output_file, 'w') as f:
            f.write(refactored)

        print(f"Refactored file written to {output_file}")
        print("Review the changes, then:")
        print(f"  mv {output_file} {input_file}")
        return 0

    except Exception as e:
        print(f"Error: {e}", file=sys.stderr)
        return 1

if __name__ == '__main__':
    sys.exit(main())
