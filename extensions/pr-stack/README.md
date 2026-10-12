# PR Stack

**PR Stack: Plan Merge** turns a pasted list of open PRs into a merge plan for a stack, bottom PR first.

**With GitHub access** (the `github` permission in `plugin.toml`; Redactor asks you the first time each session) the extension reads the open PRs of the project's repository itself, through `gh`, and opens the plan. Nothing to paste.

**Without it** (you said no, or `gh` isn't set up) the sandbox can't call GitHub, so you paste the PR list into the focused buffer:

```text
repo owner/name
<number>	<head branch>	<base branch>	<draft: true|false>
```

Generate those lines with:

```sh
gh pr list --state open --json number,headRefName,baseRefName,isDraft \
  --jq '.[] | "\(.number)\t\(.headRefName)\t\(.baseRefName)\t\(.isDraft)"'
```

The `repo` line is required. Run the command. The plan opens in a new buffer. Nothing is executed or merged by the extension.
