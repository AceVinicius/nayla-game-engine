# Token-aware source scan for test_core_invariants. Backslash continuations and
# block comments join physical lines into one logical line, and comments are
# removed, before anything is matched. Prints "path:line: text" per violation.
#   mode=calls  an unbounded string function named anywhere in code, so
#               "(strcpy)(", "strcpy /* x */ (" and function pointers count;
#               string and character literals are ignored.
#   mode=gpu    a conditional directive naming Vulkan, D3D12 or Metal.

# Appends one physical line to "code" (no comments, no literals) and to "text"
# (no comments, literals kept, for __has_include("...")).
function scan(s,    i, n, c, tok) {
    n = length(s)
    for (i = 1; i <= n; i++) {
        c = substr(s, i, 1)
        if (comment) {
            if (substr(s, i, 2) == "*/") { comment = 0; i++ }
        } else if (substr(s, i, 2) == "/*") {
            comment = 1; i++; code = code " "; text = text " "
        } else if (substr(s, i, 2) == "//") {
            return
        } else if (c ~ /[0-9]/) {
            # A whole number, so a C23 digit separator does not open a literal.
            match(substr(s, i), /^[A-Za-z0-9_.']+/)
            tok = substr(s, i, RLENGTH); i += RLENGTH - 1
            code = code tok; text = text tok
        } else if (match(substr(s, i), /^[A-Za-z_][A-Za-z0-9_]*/)) {
            tok = substr(s, i, RLENGTH); i += RLENGTH - 1
            code = code tok; text = text tok
        } else if (c == "\"" || c == "'") {
            text = text c
            for (i++; i <= n; i++) {
                tok = substr(s, i, 1)
                text = text tok
                if (tok == c) break
                if (tok == "\\") text = text substr(s, ++i, 1)
            }
            code = code " "
        } else {
            code = code c; text = text c
        }
    }
}

function report() { print file ":" start ": " text }

function flush(    rest) {
    if (mode == "gpu") {
        if (text ~ /^[ \t]*#[ \t]*(el)?if(n?def)?([^A-Za-z0-9_]|$)/ &&
            tolower(text) ~ /vulkan|d3d12|metal/) report()
    } else {
        rest = code
        while (match(rest, /[A-Za-z_][A-Za-z0-9_]*/)) {
            if (substr(rest, RSTART, RLENGTH) ~ /^(strcpy|strcat|sprintf|gets)$/) { report(); break }
            rest = substr(rest, RSTART + RLENGTH)
        }
    }
    pending = 0; spliced = ""; code = ""; text = ""
}

FNR == 1 { if (pending) flush(); comment = 0 }

{
    sub(/\r$/, "")
    if (!pending) { pending = 1; file = FILENAME; start = FNR }
    if (sub(/\\$/, "")) { spliced = spliced $0; next }
    scan(spliced $0)
    spliced = ""
    if (!comment) flush()
}

END { if (pending) { scan(spliced); flush() } }
