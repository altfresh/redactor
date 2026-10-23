# Bundled courses

Courses the editor ships with. The Umka Lessons extension (`extensions/umka-lessons`)
installs one into the user's home folder (`~/redactor-courses/<name>`) and opens it, so a
learner needs nothing but the editor.

A course is a folder with an `exercises.json`, an `exercises/` folder of programs with work
left in them, `solutions/`, and optionally `docs/explanations/<id>.md`.

| Folder | Source |
| :--- | :--- |
| `umka/` | the umka-tut repository, copied with `scripts/sync-course.sh <path to umka-tut>`; the commit it was taken from is in `umka.source-commit` |

To change an exercise, change it in the course's repository and sync; don't edit the copy.
