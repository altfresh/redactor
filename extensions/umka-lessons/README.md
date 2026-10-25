# Umka Lessons

An Umka course in the sidebar, in the style of [rustlings](https://github.com/rust-lang/rustlings).

**Start the Umka course** (a button in the panel, or the command *Umka Lessons: Start the
Umka Course*) copies the course that comes with the editor to `~/redactor-courses/umka` and
opens it; run it again later and it opens what you left, never a fresh copy. Or open the
folder of any other course as the project: it has an `exercises.json` that lists the
exercises, an `exercises/` folder of programs with work left in them, and, optionally,
`docs/explanations/<id>.md` explanations. The **Lessons** panel then shows the current
exercise, its task and its hint, and checks your work:

- **Open** shows the exercise's file. Fix what the `// TODO:` comments ask for.
- Delete the `// I AM NOT DONE` line when you are ready to check. Saving an exercise
  checks it (while the Lessons panel is open); so does **Check**.
- A check runs the program with the Umka interpreter that ships with the editor, gives it
  the exercise's input, and compares the output with what the exercise expects.
- **Hint** and **Explain** help when you are stuck, and **Show the solution** appears after
  a failed check.
- Done exercises are remembered (in `.redactor/plugins/umka-lessons/`).

## The course format (`exercises.json`)

A list of objects with `id`, `name`, `path` (the file to edit), `solution`, `hint`, an
optional `input` (what the program reads), and either `"mode": "exact"` with `expected`
or `"mode": "regex"` with a list of `patterns` that all must match the output.
umka-tut is such a course.

Needs the permissions `tasks` (to run the interpreter), `storage` (progress) and `files`
(to read the course, install the bundled one and open it).
