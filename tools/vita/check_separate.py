#!/usr/bin/env python3
"""The Vita port must not change the other versions: without its VITA_PORT blocks every shared file has to be the author's text.

  python tools/vita/check_separate.py [REF]    REF: a commit of the author's (default: BASE)

Looks at runtime/ outside runtime/src/vita and platform/vita. Prints each file that differs; exit status 1 then."""
import re
import subprocess
import sys

BASE = "0dc4b993"  # the author's last commit on the branch `vita`; after a merge of `main`: that commit of `main`
OURS = ("runtime/src/vita/", "runtime/src/platform/vita/", "runtime/include/ppc_vita.h", "runtime/include/compat_vita/")
IF = re.compile(r"\s*#\s*if(def|ndef)?\b")


def without_vita(text):
    """drop the #ifdef VITA_PORT / #if defined(VITA_PORT) && ... blocks, keep their #else side"""
    out, stack = [], []  # stack: None for other #if, else [in the Vita side]
    for line in text.splitlines():
        if IF.match(line):
            mine = re.match(r"#ifdef VITA_PORT\b|#if defined\(VITA_PORT\)( &&|\s|$)", line)
            stack.append([True] if mine else None)
            if mine:
                continue
        elif stack and re.match(r"\s*#\s*(else|endif)\b", line):
            top = stack[-1]
            if "endif" in line:
                stack.pop()
            elif top:
                top[0] = False
            if top:
                continue
        if not any(s and s[0] for s in stack):
            out.append(line)
    return out


def main():
    ref = sys.argv[1] if len(sys.argv) > 1 else BASE
    git = lambda *a: subprocess.run(("git",) + a, capture_output=True, check=True).stdout.decode("utf-8")
    names = [n for n in git("diff", "--name-only", ref, "--", "runtime").splitlines() if not n.startswith(OURS)]
    bad = 0
    for n in names:
        try:
            new = open(n, encoding="utf-8").read()
        except FileNotFoundError:
            new = ""
        old = git("show", "%s:%s" % (ref, n)) if git("ls-tree", ref, "--", n) else ""
        if without_vita(new) != old.splitlines():
            print("differs without VITA_PORT:", n)
            bad += 1
    print("%d shared file(s) touched, %d differ for the other versions" % (len(names), bad))
    return 1 if bad else 0


if __name__ == "__main__":
    assert without_vita("a\n#ifdef VITA_PORT\nb\n#ifdef X\nc\n#endif\n#else\nd\n#endif\n#ifdef X\ne\n#endif") == ["a", "d", "#ifdef X", "e", "#endif"]
    sys.exit(main())
