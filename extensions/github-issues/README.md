# GitHub Issues

A sidebar panel that lists the open issues of the project's GitHub repository.

- **Refresh** asks GitHub for the list. The first time, Redactor asks you to allow this plugin to read your pull requests and issues. Refresh is the only way it contacts GitHub.
- **Click a row** to open a buffer with the issue's number, title, author, labels, last-updated date and URL.

It is read-only. It can't create, edit, comment on or close issues. It needs `gh` installed and logged in, and a GitHub repository open. The list shows at most 200 open issues.
