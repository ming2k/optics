"""Small lexical helpers for checks on unpreprocessed C source."""

import re
from collections.abc import Iterator
from pathlib import Path


def is_library_test(path: Path) -> bool:
    """Recognize only a library's own test tree in a repository-relative path."""
    parts = path.parts
    return len(parts) >= 4 and parts[0] == "libs" and parts[2] == "tests"


# Consume a whole literal even when retaining it: "//" is not a comment.
# A digit separator in a C23 number is not the start of a character literal.
_TOKENS = re.compile(
    r'//(?:\\\n|[^\n])*|/\*.*?\*/'
    r'|(?P<string>"(?:\\.|[^"\\\n])*")'
    r"|(?<!\w)(?:u8|[LuU])?'(?:\\.|[^'\\\n])*'",
    re.DOTALL,
)


def strip_comments(text: str, *, keep_strings: bool = False) -> str:
    """Mask comments and literals without changing offsets or line numbers."""
    def mask(match: re.Match[str]) -> str:
        if keep_strings and match.lastgroup == "string":
            return match[0]
        return re.sub(r"[^\n]", " ", match[0])

    return _TOKENS.sub(mask, text)


# Shared lexical form of a call or function declaration in masked source.
CALL_RE = re.compile(r"\b([A-Za-z_]\w*)\s*\(")

# Only ordinary function definitions. Match braces on masked code so a
# diagnostic containing '}' cannot truncate a function.
_DEFINITION = re.compile(
    r"^[ \t]*[A-Za-z_][\w \t*]*?\b([A-Za-z_]\w*)\s*\([^;{}]*\)\s*\{",
    re.MULTILINE,
)


def function_spans(code: str) -> Iterator[tuple[str, int, int]]:
    """Yield name and half-open body range in already masked code."""
    for match in _DEFINITION.finditer(code):
        start = match.end() - 1
        depth = 0
        for pos in range(start, len(code)):
            if code[pos] == "{":
                depth += 1
            elif code[pos] == "}":
                depth -= 1
                if not depth:
                    yield match[1], start, pos + 1
                    break
