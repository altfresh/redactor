# A small language server for tests: LSP over stdio (Content-Length framing),
# offline. It keeps each document's text and answers about the word at the
# cursor:
#   completion      alpha, alphabet, beta (a function, a variable, a keyword)
#   hover           "**word**: a fake symbol"
#   signatureHelp   add(int a, int b), the active parameter from the commas
#   definition      the first line that has the word
#   references      every line that has it
#   rename          every whole-word occurrence, in a workspace edit
#   codeAction      "Uppercase the word" (an edit) and "Run a command"
#   formatting      trailing spaces off every line
#   documentSymbol  a symbol per line starting with "fn "
#   inlayHint       ": int" after every "= <number>"
# Opening or changing a document publishes a diagnostic per "TODO".
# `--hang METHOD` (repeatable) never answers requests of METHOD, like a hung
# server, for testing request timeouts.
# `--exit-on METHOD` (repeatable) exits with code 3 on getting METHOD, without
# answering, like a server crashing, for testing restarts.
import json
import re
import sys

docs = {}
HANG = {sys.argv[i + 1] for i in range(1, len(sys.argv) - 1) if sys.argv[i] == "--hang"}
EXIT_ON = {sys.argv[i + 1] for i in range(1, len(sys.argv) - 1) if sys.argv[i] == "--exit-on"}


def send(msg):
    body = json.dumps(msg).encode()
    sys.stdout.buffer.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
    sys.stdout.buffer.flush()


def read():
    headers = {}
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        k, v = line.split(b":", 1)
        headers[k.strip().lower()] = v.strip()
    return json.loads(sys.stdin.buffer.read(int(headers[b"content-length"])))


def lines_of(uri):
    return docs.get(uri, "").split("\n")


def word_at(uri, pos):
    line = lines_of(uri)[pos["line"]] if pos["line"] < len(lines_of(uri)) else ""
    for m in re.finditer(r"\w+", line):
        if m.start() <= pos["character"] <= m.end():
            return m.group(0), m.start(), m.end()
    return "", pos["character"], pos["character"]


def rng(line, start, end):
    return {"start": {"line": line, "character": start}, "end": {"line": line, "character": end}}


def occurrences(uri, word):
    found = []
    for i, line in enumerate(lines_of(uri)):
        for m in re.finditer(r"\b%s\b" % re.escape(word), line):
            found.append(rng(i, m.start(), m.end()))
    return found


def publish(uri):
    diags = []
    for i, line in enumerate(lines_of(uri)):
        for m in re.finditer(r"TODO", line):
            diags.append({"range": rng(i, m.start(), m.end()), "severity": 2, "source": "fake",
                          "code": "todo", "message": "Something to do here"})
    send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics",
          "params": {"uri": uri, "diagnostics": diags}})


def apply_change(uri, change):
    if "range" not in change:
        docs[uri] = change["text"]
        return
    ls = lines_of(uri)
    r = change["range"]
    def offset(p):
        return sum(len(l) + 1 for l in ls[:p["line"]]) + p["character"]
    text = docs[uri]
    docs[uri] = text[:offset(r["start"])] + change["text"] + text[offset(r["end"]):]


def answer(msg):
    method, params = msg.get("method"), msg.get("params") or {}
    uri = (params.get("textDocument") or {}).get("uri", "")
    pos = params.get("position", {"line": 0, "character": 0})
    if method == "initialize":
        return {"capabilities": {
            "textDocumentSync": 2,
            "completionProvider": {"triggerCharacters": ["."]},
            "hoverProvider": True,
            "signatureHelpProvider": {"triggerCharacters": ["(", ","]},
            "definitionProvider": True, "referencesProvider": True,
            "renameProvider": True, "codeActionProvider": True,
            "documentFormattingProvider": True, "documentSymbolProvider": True,
            "inlayHintProvider": True}}
    if method == "textDocument/completion":
        return {"isIncomplete": False, "items": [
            {"label": "alpha", "kind": 3, "detail": "fn alpha()", "insertText": "alpha"},
            {"label": "alphabet", "kind": 6, "detail": "var alphabet"},
            {"label": "beta", "kind": 14}]}
    if method == "textDocument/hover":
        word = word_at(uri, pos)[0]
        return {"contents": {"kind": "markdown", "value": "**%s**: a fake symbol" % word}} if word else None
    if method == "textDocument/signatureHelp":
        line = lines_of(uri)[pos["line"]][:pos["character"]]
        return {"signatures": [{"label": "add(int a, int b)",
                                "parameters": [{"label": "int a"}, {"label": "int b"}]}],
                "activeSignature": 0, "activeParameter": line[line.rfind("("):].count(",")}
    if method in ("textDocument/definition", "textDocument/declaration",
                  "textDocument/typeDefinition", "textDocument/implementation"):
        found = occurrences(uri, word_at(uri, pos)[0])
        return {"uri": uri, "range": found[0]} if found else None
    if method == "textDocument/references":
        return [{"uri": uri, "range": r} for r in occurrences(uri, word_at(uri, pos)[0])]
    if method == "textDocument/documentHighlight":
        return [{"range": r, "kind": 1} for r in occurrences(uri, word_at(uri, pos)[0])]
    if method == "textDocument/rename":
        word = word_at(uri, pos)[0]
        return {"changes": {uri: [{"range": r, "newText": params["newName"]} for r in occurrences(uri, word)]}}
    if method == "textDocument/codeAction":
        r = params["range"]
        word, start, end = word_at(uri, r["start"])
        return [{"title": "Uppercase the word", "kind": "quickfix",
                 "edit": {"changes": {uri: [{"range": rng(r["start"]["line"], start, end), "newText": word.upper()}]}}},
                {"title": "Run a command", "command": {"title": "Run", "command": "fake.run"}}]
    if method == "workspace/executeCommand":
        return None
    if method == "textDocument/formatting":
        ls = lines_of(uri)
        return [{"range": rng(i, len(l.rstrip(" ")), len(l)), "newText": ""}
                for i, l in enumerate(ls) if l != l.rstrip(" ")]
    if method == "textDocument/documentSymbol":
        return [{"name": l[3:].split("(")[0], "kind": 12, "range": rng(i, 0, len(l)), "selectionRange": rng(i, 3, 6)}
                for i, l in enumerate(lines_of(uri)) if l.startswith("fn ")]
    if method == "workspace/symbol":
        return []
    if method == "textDocument/inlayHint":
        hints = []
        for i, l in enumerate(lines_of(uri)):
            for m in re.finditer(r"(\w+) = \d+", l):
                hints.append({"position": {"line": i, "character": m.end(1)}, "label": ": int", "kind": 1})
        return hints
    if method == "shutdown":
        return None
    return None


while True:
    msg = read()
    if msg is None:
        break
    method, params = msg.get("method"), msg.get("params") or {}
    if method == "exit":
        break
    if method in EXIT_ON:
        sys.exit(3)
    if method == "textDocument/didOpen":
        doc = params["textDocument"]
        docs[doc["uri"]] = doc["text"]
        publish(doc["uri"])
    elif method == "textDocument/didChange":
        uri = params["textDocument"]["uri"]
        for change in params["contentChanges"]:
            apply_change(uri, change)
        publish(uri)
    elif method in HANG:
        pass
    elif "id" in msg and method is not None:
        send({"jsonrpc": "2.0", "id": msg["id"], "result": answer(msg)})
