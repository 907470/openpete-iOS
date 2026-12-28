"""Lexical view of a C source file: tokens, and the top-level chunks a file is made of.

Works on the text alone, so it reads every conditional arm and needs no
compile database: a move gives the same result on every revision that holds
the moved code. A chunk is a run of whole lines: a comment, a preprocessor
directive, a top-level `#if` ... `#endif` region, or one declaration or
definition with the comments that trail it on its last line.
"""
import re
from dataclasses import dataclass, field

TOKEN = re.compile(r"""
    (?P<com>/\*.*?\*/|//(?:\\\n|[^\n])*)
  | (?P<str>(?:u8|[LuU])?"(?:\\.|[^"\\\n])*")
  | (?P<chr>[LuU]?'(?:\\.|[^'\\\n])*')
  | (?P<id>[A-Za-z_$][A-Za-z0-9_$]*)
  | (?P<num>\.?[0-9](?:[eEpP][+-]|[A-Za-z0-9_.])*)
  | (?P<nl>\n)
  | (?P<ws>(?:[ \t\r\f\v]|\\\n)+)
  | (?P<p>->|.)
""", re.VERBOSE | re.DOTALL)

# Identifiers that take a parenthesised argument and name nothing.
ATTRIBUTE = re.compile(r"^(?:__attribute__|__attribute|__declspec|__asm__|__asm|asm|_Alignas|"
                       r"OP_[A-Z][A-Z0-9_]*)$")
TYPE_CALLS = {"_Atomic", "__typeof__", "typeof", "OP_ROLE_ATOMIC"}


class SplitError(Exception):
    """The text cannot be split, or a request on it cannot be met."""


@dataclass
class Tok:
    """One token: its kind, text and offsets."""
    kind: str
    text: str
    start: int
    end: int


def lex(text):
    """Return the tokens of text; a directive is one `dir` token over its whole logical line."""
    out, pos, bol = [], 0, True
    while pos < len(text):
        m = TOKEN.match(text, pos)
        kind = m.lastgroup
        if kind == "p" and m.group() == "#" and bol:
            end = pos
            while end < len(text):
                n = TOKEN.match(text, end)
                if n.lastgroup == "nl":
                    break
                end = n.end()
            out.append(Tok("dir", text[pos:end], pos, end))
            pos = end
            continue
        out.append(Tok(kind, m.group(), pos, m.end()))
        if kind == "nl":
            bol = True
        elif kind not in ("ws", "com"):
            bol = False
        pos = m.end()
    return out


def directive(tok):
    """Return the name of a directive token (`define`, `if`, ...)."""
    m = re.match(r"#\s*([a-z_]+)", tok.text)
    return m.group(1) if m else ""


@dataclass
class Chunk:
    """A run of whole lines of a file, `blank` blank lines standing before it."""
    kind: str                 # comment | directive | cond | func | proto | var | type | other
    names: list
    text: str
    line: int
    blank: int = 0
    inner: list = field(default_factory=list)   # the chunks inside a cond

    def keys(self):
        """Return the (kind, name) pairs this chunk defines, those inside a conditional included."""
        if self.kind == "cond":
            return [k for c in self.inner for k in c.keys()]
        if self.kind == "directive":
            return [("macro", n) for n in self.names]
        return [(self.kind, n) for n in self.names]


def code(toks):
    """Return the tokens that are code: no space, comment or directive."""
    return [t for t in toks if t.kind not in ("ws", "nl", "com", "dir")]


def flatten(toks):
    """Return the depth-0 elements of code tokens: a Tok, or a (bracket, [Tok]) group."""
    out, stack = [], []
    close = {"(": ")", "[": "]", "{": "}"}
    for t in toks:
        if t.kind == "p" and t.text in close:
            stack.append((t.text, []))
        elif t.kind == "p" and t.text in ")]}" and stack:
            g = stack.pop()
            if stack:
                stack[-1][1].extend([Tok("p", g[0], 0, 0), *g[1], t])
            else:
                out.append(g)
        elif stack:
            stack[-1][1].append(t)
        else:
            out.append(t)
    return out


def _is(e, text):
    return isinstance(e, Tok) and e.text == text


def _strip_attributes(elems):
    """Drop attribute words with their argument groups."""
    out, i = [], 0
    while i < len(elems):
        e = elems[i]
        nxt = elems[i + 1] if i + 1 < len(elems) else None
        if isinstance(e, Tok) and e.kind == "id" and ATTRIBUTE.match(e.text) and e.text not in TYPE_CALLS:
            if isinstance(nxt, tuple) and nxt[0] == "(":
                i += 2
                continue
            if e.text == "OP_NO_THREAD_SAFETY_ANALYSIS":
                i += 1
                continue
        out.append(e)
        i += 1
    return out


def _declarator(elems):
    """Return the name one declarator declares and whether it declares a function, or (None, False)."""
    for i, e in enumerate(elems):
        if isinstance(e, tuple) and e[0] == "(" and e[1] and e[1][0].text in "*^":
            ids = [t.text for t in e[1] if t.kind == "id" and t.text not in ("const", "volatile", "_Nullable")]
            return (ids[0] if ids else None), False
        if (isinstance(e, tuple) and e[0] == "(" and i and isinstance(elems[i - 1], Tok)
                and elems[i - 1].kind == "id" and elems[i - 1].text not in TYPE_CALLS):
            return elems[i - 1].text, True
    ids = [e.text for e in elems if isinstance(e, Tok) and e.kind == "id"]
    return (ids[-1] if ids else None), False


def classify(toks):
    """Return (kind, names) of one top-level declaration or definition given its code tokens."""
    elems = _strip_attributes(flatten(toks))
    words = [e.text for e in elems if isinstance(e, Tok)]
    if not words or words == [";"]:
        return "other", []
    if words[0] in ("_Static_assert", "static_assert", "_Pragma"):
        return "other", []
    body = isinstance(elems[-1], tuple) and elems[-1][0] == "{"
    if body and "typedef" not in words:
        return "func", [_declarator(elems[:-1])[0]]
    if _is(elems[-1], ";"):
        elems = elems[:-1]
    tags = []
    for i, e in enumerate(elems):
        if isinstance(e, Tok) and e.text in ("struct", "union", "enum"):
            rest = elems[i + 1:i + 3]
            if len(rest) == 2 and isinstance(rest[0], Tok) and isinstance(rest[1], tuple) and rest[1][0] == "{":
                tags.append(rest[0].text)
            elif e.text == "enum" and rest and isinstance(rest[0], tuple):
                tags += _enumerators(rest[0][1])
    if words[0] == "typedef":
        name = _declarator(_drop_bodies(elems))[0]
        return "type", [name] + [t for t in tags if t != name]
    names, part, init = [], [], False
    decls = _drop_bodies(elems)
    fn = False
    for e in decls + [Tok("p", ",", 0, 0)]:
        if _is(e, ","):
            if part and not (len(part) == 1 and names == [] and tags):
                n, isfn = _declarator(part)
                fn = fn or isfn
                if n:
                    names.append(n)
            part, init = [], False
        elif _is(e, "="):
            init = True
        elif not init:
            part.append(e)
    if tags and (not names or names == [None] or _only_tag(elems)):
        return "type", tags
    if _only_forward_tag(elems):
        return "other", []
    return ("proto" if fn else "var"), names


def _enumerators(toks):
    """Return the enumerator names of an enum body."""
    names, want = [], True
    for e in flatten(toks):
        if want and isinstance(e, Tok) and e.kind == "id":
            names.append(e.text)
            want = False
        elif _is(e, ","):
            want = True
    return names


def _drop_bodies(elems):
    """Drop the `{...}` of a struct, union or enum definition and keep an initialiser's `=` as its mark."""
    return [e for e in elems if not (isinstance(e, tuple) and e[0] == "{")]


def _only_tag(elems):
    """Return whether nothing is declared after the closing brace of a tagged definition."""
    last = max((i for i, e in enumerate(elems) if isinstance(e, tuple) and e[0] == "{"), default=-1)
    return last == len(elems) - 1


def _only_forward_tag(elems):
    """Return whether the elements are a bare `struct name`."""
    w = [e.text for e in elems if isinstance(e, Tok)]
    return len(w) == 2 and len(elems) == 2 and w[0] in ("struct", "union", "enum")


def is_function_open(toks):
    """Return whether the `{` that follows these depth-0 code tokens opens a function body."""
    elems = flatten(toks)
    words = {e.text for e in elems if isinstance(e, Tok)}
    if "typedef" in words or "=" in words:
        return False
    return _declarator(_strip_attributes(elems))[1]


def chunks(text, first_line=1):
    """Split text into its top-level chunks; `render` gives the text back."""
    toks, out, i, blank = lex(text), [], 0, 0
    line_of = first_line

    def eol(j):
        """Return the index after the newline that ends the logical line of token j, comments included."""
        while j < len(toks) and toks[j].kind in ("ws", "com"):
            j += 1
        return j

    while i < len(toks):
        t = toks[i]
        k = eol(i) if t.kind == "ws" else i
        if t.kind == "nl" or (t.kind == "ws" and (k == len(toks) or toks[k].kind == "nl")
                              and not any(x.kind == "com" for x in toks[i:k])):
            j = k if t.kind == "ws" else i
            blank += 1
            line_of += 1
            i = j + 1
            continue
        begin = i
        kind, names, inner = "comment", [], []
        j = i
        while toks[j].kind == "ws":
            j += 1
        if toks[j].kind == "com":
            j = eol(j)
            if j < len(toks) and toks[j].kind != "nl":
                raise SplitError(f"line {line_of}: a comment and code share a line")
        elif toks[j].kind == "dir":
            d = directive(toks[j])
            if d in ("if", "ifdef", "ifndef"):
                kind, depth, first = "cond", 0, j
                while True:
                    if j >= len(toks):
                        raise SplitError(f"line {line_of}: #if without #endif")
                    if toks[j].kind == "dir":
                        d = directive(toks[j])
                        depth += (d in ("if", "ifdef", "ifndef")) - (d == "endif")
                        if depth == 0:
                            break
                    j += 1
                inner = _arms(text, toks, first, j)
            else:
                kind = "directive"
                m = re.match(r"#\s*define\s+([A-Za-z_]\w*)", toks[j].text)
                names = [m.group(1)] if m else []
            j += 1
        else:
            j, kind, names = _unit(toks, j, line_of)
            j = eol(j)
            while j < len(toks) and toks[j].kind != "nl":      # another declaration on the line
                j, k2, n2 = _unit(toks, j, line_of)
                if k2 != kind:
                    raise SplitError(f"line {line_of}: a {kind} and a {k2} share a line")
                names = names + n2
                j = eol(j)
        end = toks[j].end if j < len(toks) else len(text)
        body = text[toks[begin].start:end]
        if not body.endswith("\n"):
            body += "\n"
        out.append(Chunk(kind, names, body, line_of, blank, inner))
        line_of += body.count("\n")
        blank = 0
        i = j + 1
    return out


def _arms(text, toks, first, last):
    """Return the chunks inside the arms of a conditional region, each arm split on its own."""
    out, depth, start = [], 0, None
    for j in range(first, last + 1):
        if toks[j].kind != "dir":
            continue
        d = directive(toks[j])
        if depth == 1 and d in ("else", "elif", "endif"):
            out += chunks(text[start:toks[j].start])
        depth += (d in ("if", "ifdef", "ifndef")) - (d == "endif")
        if depth == 1 and d not in ("endif",) and (j == first or d in ("else", "elif")):
            start = toks[j].end + 1
    return out


def _unit(toks, j, line):
    """Scan one declaration or definition from token j; return (index after it, kind, names).

    An attribute that ends its text without a declaration, as one in a conditional arm of its own before the
    declaration it belongs to, is a directive that names nothing.
    """
    seen, depth, saved = [], 0, []
    function = False
    while j < len(toks):
        t = toks[j]
        if t.kind == "dir":
            d = directive(t)
            if d in ("if", "ifdef", "ifndef"):
                saved.append(depth)
            elif d in ("else", "elif"):
                depth = saved[-1]
            elif d == "endif":
                saved.pop()
        elif t.kind not in ("ws", "nl", "com"):
            if t.kind == "p" and t.text in "([{":
                if t.text == "{" and depth == 0 and not function:
                    function = is_function_open(seen)
                depth += 1
            seen.append(t)
            if t.kind == "p" and t.text in ")]}":
                depth -= 1
                if depth == 0 and t.text == "}" and function:
                    return (j + 1, *classify(seen))
            if t.kind == "p" and t.text == ";" and depth == 0:
                return (j + 1, *classify(seen))
        j += 1
    if depth == 0 and _is_attribute(seen):
        return j, "directive", []
    raise SplitError(f"line {line}: a declaration does not end")


def _is_attribute(seen):
    """Return whether code tokens are one __attribute__ specifier and nothing after it."""
    if len(seen) < 3 or seen[0].text != "__attribute__" or seen[1].text != "(" or seen[-1].text != ")":
        return False
    depth = 0
    for i, t in enumerate(seen[1:], 1):
        depth += (t.text == "(") - (t.text == ")")
        if depth == 0:
            return i == len(seen) - 1
    return False


def render(chs):
    """Return the text of a chunk list, each chunk after its blank lines."""
    return "".join("\n" * c.blank + c.text for c in chs)


def map_tokens(text, fn):
    """Return text with fn(token, previous code token) in place of each token fn answers for."""
    out, prev = [], None
    for t in lex(text):
        if t.kind == "dir":
            r = _map_directive(t.text, fn)
        else:
            r = fn(t, prev)
        out.append(t.text if r is None else r)
        if t.kind not in ("ws", "nl", "com", "dir"):
            prev = t
    return "".join(out)


def _map_directive(text, fn):
    out, prev, pos = [], None, 0
    while pos < len(text):
        m = TOKEN.match(text, pos)
        t = Tok(m.lastgroup, m.group(), pos, m.end())
        r = fn(t, prev)
        out.append(t.text if r is None else r)
        if t.kind not in ("ws", "nl", "com"):
            prev = t
        pos = m.end()
    return "".join(out)


def rename(text, names):
    """Return text with whole identifiers renamed in code and comments, strings and member accesses left alone."""
    if not names:
        return text
    word = re.compile(r"\b(?:%s)\b" % "|".join(map(re.escape, names)))

    def one(t, prev):
        if t.kind == "com":
            return word.sub(lambda m: names[m.group()], t.text)
        if t.kind == "id" and t.text in names:
            if prev is not None and prev.text in (".", "->"):
                return None
            return names[t.text]
        return None
    return map_tokens(text, one)
