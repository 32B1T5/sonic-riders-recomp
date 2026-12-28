#!/usr/bin/env python3
"""The Vita port must not change the other versions: without its VITA_PORT blocks every shared file has to be the author's text.

  python vita/tools/check_separate.py [REF]    REF: a commit of the author's (default: BASE)

Looks at runtime/. Prints each file that differs; exit status 1 then."""
import re
import subprocess
import sys

BASE = "9ae74da7"  # the commit of the author's `main` merged last
IF = re.compile(r"\s*#\s*if(def|ndef)?\b")


def without_vita(text):
    """drop the #ifdef VITA_PORT / #if defined(VITA_PORT) && ... blocks (and those for __vita__), keep their #else side"""
    out, stack = [], []  # stack: None for other #if, else [in the Vita side]
    elifs = []           # per #if: inside its #elif defined(__vita__) part
    for line in text.splitlines():
        line = line.replace(" && !defined(__vita__)", "")
        if IF.match(line):
            elifs.append(False)
        elif elifs and re.match(r"\s*#\s*(elif|else|endif)\b", line):
            elifs[-1] = line.startswith("#elif defined(__vita__)")
            if "endif" in line:
                elifs.pop()
        if any(elifs):
            continue
        if IF.match(line):
            mine = re.match(r"#ifdef (VITA_PORT|__vita__)\b|#if defined\((VITA_PORT|__vita__)\)( &&|\s|$)", line)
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
    names = [n for n in git("diff", "--name-only", ref, "--", "runtime").splitlines()]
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
    assert without_vita("#if X\na\n#elif defined(__vita__)\nb\n#else\nc\n#endif") == ["#if X", "a", "#else", "c", "#endif"]
    sys.exit(main())
