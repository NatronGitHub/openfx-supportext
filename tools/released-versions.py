#!/usr/bin/env python3
"""Prints the plug-in majors of a release, for the major check of a repository.

For each plug-in identifier that a release shipped, the highest major that the
release registered. The calling repository checks its plug-ins against this
list: no major is more than 1 above the release's, and a plug-in that the
release did not ship is major 1. A saved project needs at most one new major
per release cycle (an incompatible change), and an unreleased major changes in
place.

Usage:

    released-versions.py CONFIG [TAG] > tests/released-versions.txt

CONFIG is a JSON file of the calling repository (the repository is the git
work tree that contains it). TAG is the release tag; by default, the newest
<tag_prefix>X.Y.Z tag that is an ancestor of HEAD (release candidates and
betas, <tag_prefix>X.Y.Z-*, are not releases). The tag must be fetched.

The output is a line "# release TAG DATE" (the commit date of the tag), the
"header" lines of CONFIG, then one line "identifier major" per plug-in, sorted.

The sources are read at the tag (git show), without building them:
- the sources of the release build, from its Makefiles when the tree at the tag
  has all of the "make" Makefiles (the releases built with make), else from
  CMake ("cmake_target" or "cmake_plugin_function");
- in them, each mRegisterPluginFactoryInstance(p) and the declaration of p,
  "Factory p(identifier, major, minor);" or, for a versioned factory
  (mDeclarePluginFactoryVersioned), "Factory<major> p(identifier, minor);",
  whose identifier and major are literals or macros (#define in the source or
  in the headers of the repository that it includes);
- registrations inside "#ifdef DEBUG" blocks (debug builds only) are left out.
It never guesses about the plug-ins: it stops with an error on a declaration it
cannot evaluate, a macro with two different definitions, sources under a
Makefile or CMake condition that is not in CONFIG, or a registration under
"#if 0", in the #else of "#ifndef DEBUG", or under a condition on DEBUG other
than "#ifdef DEBUG", "#if defined(DEBUG)" and their negations (and the #else of
"#ifdef DEBUG"). Any other #if condition is taken as compiled.

CONFIG keys (all but tag_prefix are optional):
- "tag_prefix": the prefix of the release tags, such as "Natron-".
- "header": the comment lines printed after the "# release" line.
- "make": {"makefiles": [paths], "conditions": {condition: bool}}. The
  PLUGINOBJECTS of each Makefile; each conditional line (ifeq, ifneq, ifdef,
  ifndef), without its spaces, is looked up in "conditions": whether the
  release build had it on.
- "cmake_target": {"file": path, "target": name, "conditions": {cond: bool}}.
  The sources of add_ofx_plugin(<target> ${SOURCES}): the words of
  set(SOURCES ...) and list(APPEND SOURCES ...), and those of the object
  libraries (add_library(name OBJECT ...)) that target_link_libraries(<target>
  ...) links. Each if() and elseif() condition, its spaces collapsed, is looked
  up in "conditions".
- "cmake_plugin_function": {"file": path, "function": name, "skip": word,
  "dirs": [directories]}. The .cpp files directly in the directory of each
  <function>(<dir> ...) or <function>(... DIR <dir> ...) call without the word
  "skip", or in its SOURCES, and in "dirs".
"""

import json
import os
import re
import subprocess
import sys

PROG = "released-versions.py"


def fail(msg):
    """Exits with an error message.

    Args:
        msg: the message, without the program name.
    """
    sys.exit("%s: %s" % (PROG, msg))


class Repo:
    """A git repository.

    Attributes:
        top: the root of its work tree.
    """

    def __init__(self, top):
        self.top = top

    def git(self, *args):
        """Runs git in the repository.

        Args:
            *args: the git command and its arguments.

        Returns:
            The standard output of git.

        Raises:
            subprocess.CalledProcessError: git fails.
        """
        return subprocess.run(("git", "-C", self.top) + args, check=True,
                              capture_output=True, text=True,
                              errors="replace").stdout

    def show(self, tag, path):
        """Returns the text of path at tag.

        Raises:
            subprocess.CalledProcessError: path is not in the tree at tag.
        """
        return self.git("show", "%s:%s" % (tag, path))


def version(tag, prefix):
    """Returns the version tuple (X, Y, Z) of a <prefix>X.Y.Z tag."""
    return tuple(int(x) for x in tag[len(prefix):].split("."))


def default_tag(repo, prefix):
    """Returns the newest <prefix>X.Y.Z tag that is an ancestor of HEAD.

    Release candidates and betas (<prefix>X.Y.Z-*) are not releases. Exits with
    an error if there is no such tag.
    """
    tags = [t for t in repo.git("tag", "--merged", "HEAD", "--list",
                                prefix + "*").split()
            if re.fullmatch(re.escape(prefix) + r"\d+\.\d+\.\d+", t)]
    if not tags:
        fail("no %sX.Y.Z tag is an ancestor of HEAD (git fetch --tags)"
             % prefix)
    return max(tags, key=lambda t: version(t, prefix))


def _keep_literal(m):
    """Returns a literal match unchanged and a comment as its newlines."""
    s = m.group(0)
    return s if s[0] != "/" else "\n" * s.count("\n")


def strip_comments(text):
    """Returns the C++ text without its comments.

    Each comment is replaced by its newlines. String and character literals
    are kept as they are: a "//", "/*" or quote inside one starts no comment
    or string. A quote after a letter, a digit or "_" (a digit separator:
    1'000) starts no character literal.
    """
    return re.sub(r"(?<!\w)(?:u8|[uUL])?'(?:\\.|[^'\\\n])+'"
                  r"|\"(?:\\.|[^\"\\])*\""
                  r"|//[^\n]*|/\*.*?\*/",
                  _keep_literal, text, flags=re.S)


def makefile_sources(repo, tag, cpp, makefile, conditions):
    """Returns the .cpp files of the PLUGINOBJECTS that a Makefile builds.

    Exits with an error on PLUGINOBJECTS under a condition that is not in
    conditions, or on an object that matches several .cpp files.

    Args:
        repo: the repository.
        tag: the release tag.
        cpp: the .cpp files of the tree at tag.
        makefile: the path of the Makefile.
        conditions: {conditional line without spaces: whether it is on}.

    Returns:
        The paths in cpp that PLUGINOBJECTS lists.
    """
    text = repo.show(tag, makefile).replace("\\\n", " ")
    stems = []
    stack = []  # whether each open conditional is on (None: unknown)
    for line in text.splitlines():
        cond = re.sub(r"\s", "", line)
        if cond.startswith(("ifeq", "ifneq", "ifdef", "ifndef")):
            stack.append(conditions.get(cond))
        elif cond == "else" and stack:
            stack[-1] = None if stack[-1] is None else not stack[-1]
        elif cond == "endif" and stack:
            stack.pop()
        else:
            m = re.match(r"\s*PLUGINOBJECTS\s*\+?=(.*)$", line)
            if m and None in stack:
                fail("%s:%s: PLUGINOBJECTS under a condition that is not in"
                     " the configuration: %r" % (tag, makefile, line.strip()))
            if m and all(stack):
                stems += [w[:-2] for w in m.group(1).split()
                          if w.endswith(".o")]
    by_stem = {}
    for f in cpp:
        by_stem.setdefault(os.path.basename(f)[:-4], []).append(f)
    for s in stems:
        if len(by_stem.get(s, [])) > 1:
            fail("%s: %s.o matches %s" % (tag, s, " ".join(by_stem[s])))
    # the objects of the submodules are not in the tree: no plug-in
    return [f for s in stems for f in by_stem.get(s, [])]


def cmake_target_sources(repo, tag, tree, conf):
    """Returns the .cpp files of a CMake add_ofx_plugin() target.

    Exits with an error on a source command under an if() condition that is
    not in the configuration, on a .cpp file that is neither in the tree nor in
    a submodule, and when the target gets other sources (target_sources(), a
    .cpp in add_ofx_plugin(), no ${SOURCES} there, or no add_ofx_plugin()).

    Args:
        repo: the repository.
        tag: the release tag.
        tree: the files of the tree at tag.
        conf: the "cmake_target" configuration.

    Returns:
        The .cpp files of the target that are in the tree.
    """
    path, target = conf.get("file", "CMakeLists.txt"), conf["target"]
    conditions = conf.get("conditions", {})
    text = re.sub(r'"(?:\\.|[^"\\])*"|#[^\n]*',
                  lambda m: m.group(0) if m.group(0)[0] == '"' else "",
                  repo.show(tag, path))
    words, objects, linked = [], {}, []
    stack = []  # [whether the branch is on (None: unknown), whether one was]
    for m in re.finditer(r"\b(\w+)\s*\(((?:[^()]|\([^()]*\))*)\)", text):
        cmd, args = m.group(1).lower(), m.group(2)
        cond = conditions.get(" ".join(args.split()))
        if cmd == "if":
            stack.append([cond, bool(cond)])
        elif cmd in ("elseif", "else") and stack:
            on, done = stack[-1]
            if on is None:
                pass  # an unknown chain stays unknown
            elif done:
                on = False
            elif cmd == "elseif":
                on = cond
            else:
                on = True
            stack[-1] = [on, done or bool(on)]
        elif cmd == "endif" and stack:
            stack.pop()
        else:
            a = args.split()
            plugin = ("${SOURCES}" in a
                      and not any(w.endswith(".cpp") for w in a))
            if a[:1] == [target] and (cmd == "target_sources"
                                      or cmd == "add_ofx_plugin"
                                      and not plugin):
                fail("%s:%s: %s(%s): %s's sources are not only ${SOURCES}"
                     " and its object libraries"
                     % (tag, path, cmd, " ".join(a), target))
            if (cmd == "set" and a[:1] == ["SOURCES"]
                    or cmd == "list" and a[:2] == ["APPEND", "SOURCES"]
                    or cmd == "add_library" and a[1:2] == ["OBJECT"]
                    or cmd == "target_link_libraries" and a[:1] == [target]):
                if None in [on for on, _ in stack]:
                    fail("%s:%s: %s(%s) under a condition that is not in the"
                         " configuration" % (tag, path, cmd, " ".join(a)))
                if all(on for on, _ in stack):
                    if cmd == "add_library":
                        objects[a[0]] = a[2:]
                    elif cmd == "target_link_libraries":
                        linked += a[1:]
                    else:
                        words += a
    if stack:
        fail("%s:%s: an if() without endif()" % (tag, path))
    if not re.search(r"\badd_ofx_plugin\s*\(\s*%s\s" % re.escape(target),
                     text):
        fail("%s:%s: no add_ofx_plugin(%s ...)" % (tag, path, target))
    words += [w for name in linked for w in objects.get(name, [])]
    cpp = []
    for f in (w for w in words if w.endswith(".cpp")):
        if f in tree:
            cpp.append(f)
        elif not any(f.startswith(d + "/") for d in tree):
            # (a submodule's file has no plug-in)
            fail("%s:%s: %s is not in the tree" % (tag, path, f))
    return cpp


def cmake_function_sources(repo, tag, cpp, conf):
    """Returns the .cpp files of the plug-in directories of a CMake function.

    Args:
        repo: the repository.
        tag: the release tag.
        cpp: the .cpp files of the tree at tag.
        conf: the "cmake_plugin_function" configuration.

    Returns:
        The paths in cpp that are directly in a directory of a <function>()
        call without the "skip" word (or listed in its SOURCES), or in "dirs".
    """
    text = re.sub(r"#[^\n]*", "", repo.show(tag, conf["file"]))
    dirs = [d.rstrip("/") + "/" for d in conf.get("dirs", [])]
    skip = conf.get("skip")
    for m in re.finditer(r"^\s*%s\(([^)]*)\)" % re.escape(conf["function"]),
                         text, re.M):
        words = m.group(1).split()
        if skip and skip in words:
            continue
        d = words[words.index("DIR") + 1] if "DIR" in words else words[0]
        dirs.append(d.rstrip("/") + "/")
        if "SOURCES" in words:
            dirs += [w for w in words[words.index("SOURCES") + 1:]
                     if w.endswith(".cpp")]
    return [f for f in cpp
            if any(f == d or (f.startswith(d) and "/" not in f[len(d):])
                   for d in dirs)]


class Source:
    """A source file at the tag, with its #defines and its includes' #defines.

    Attributes:
        repo: the repository.
        tag: the release tag.
        tree: the files of the tree at tag.
        defines: {macro: set of its definitions} of the file and its includes.
        text: the text of the file without comments.
    """

    def __init__(self, repo, tag, path, tree):
        """Reads path at tag and collects its #defines.

        Raises:
            subprocess.CalledProcessError: a file is missing at tag.
        """
        self.repo, self.tag, self.tree = repo, tag, tree
        self.defines = {}
        self.text = self.read(path, set())

    def read(self, path, seen):
        """Reads a file and collects its and its includes' #defines.

        Args:
            path: the path of the file.
            seen: the paths already read; path is added to it.

        Returns:
            The text of path without comments.
        """
        seen.add(path)
        text = strip_comments(self.repo.show(self.tag, path))
        for m in re.finditer(r'^\s*#\s*include\s*"([^"]+)"', text, re.M):
            inc = os.path.normpath(os.path.join(os.path.dirname(path),
                                                m.group(1)))
            if inc not in self.tree:
                # found through an include directory (-I): the one file of
                # the tree with that path
                found = [f for f in self.tree
                         if f.endswith("/" + m.group(1))]
                inc = found[0] if len(found) == 1 else None
            if inc and inc not in seen:
                self.read(inc, seen)
        for m in re.finditer(r"^\s*#\s*define\s+(\w+)[ \t]+([^\n]*)", text,
                             re.M):
            self.defines.setdefault(m.group(1), set()).add(m.group(2).strip())
        return text

    def value(self, expr, depth=0):
        """Evaluates a string or integer expression of literals and macros.

        Args:
            expr: the expression.
            depth: the macro expansion depth.

        Returns:
            The str or int value of expr.

        Raises:
            ValueError: a token is not a literal or a macro, a macro has
                several different definitions or loops, or the tokens do not
                make one value.
        """
        if depth > 20:
            raise ValueError("macro loop: " + expr)
        out = []
        for tok in re.findall(r'"(?:\\.|[^"\\])*"|\w+|\S', expr.strip()):
            if tok[0] == '"':
                out.append(tok[1:-1])
            elif tok.isdigit():
                out.append(int(tok))
            elif tok in self.defines:
                if len(self.defines[tok]) > 1:
                    raise ValueError(
                        "several definitions of %s: %s"
                        % (tok, " | ".join(sorted(self.defines[tok]))))
                out.append(self.value(next(iter(self.defines[tok])),
                                      depth + 1))
            elif tok in "()":
                continue
            else:
                raise ValueError("cannot evaluate %r in %r" % (tok, expr))
        if len(out) == 1:
            return out[0]
        if all(isinstance(v, str) for v in out):
            return "".join(out)
        raise ValueError("cannot evaluate " + expr)


def debug_only(text, pos):
    """Returns whether pos is in an #if block that only debug builds compile.

    "#ifdef DEBUG" and "#if defined(DEBUG)" are debug-only, their #else is
    not; the #else of "#ifndef DEBUG" and "#if !defined(DEBUG)" is. Any other
    condition that does not name DEBUG (NDEBUG included) is taken as compiled.

    Args:
        text: the C++ text, without comments.
        pos: an offset in text.

    Returns:
        True if pos is in a debug-only block.

    Raises:
        ValueError: pos is under "#if 0" ("#if (0)", "#if false"), in the #else
            or #elif of "#ifndef DEBUG", or under any other condition that
            names DEBUG (#elif included).
    """
    # one entry per open block: "debug" (debug builds only), "ndebug" (#ifndef
    # DEBUG), "else" (its #else or #elif), "zero" (#if 0), "unknown" (another
    # DEBUG condition), or None (any other condition); "else", "zero" and
    # "unknown" raise
    defined = r"defined\s*(?:\(\s*DEBUG\s*\)|\s+DEBUG)"
    stack = []
    for m in re.finditer(r"^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b"
                         r"([^\n]*)", text[:pos], re.M):
        kind, cond = m.group(1), m.group(2).strip()
        state = None
        if re.search(r"\bDEBUG\b", cond):
            if (kind == "ifdef" and cond == "DEBUG"
                    or kind == "if" and re.fullmatch(defined, cond)):
                state = "debug"
            elif (kind == "ifndef" and cond == "DEBUG"
                  or kind == "if" and re.fullmatch(r"!\s*" + defined, cond)):
                state = "ndebug"
            else:
                state = "unknown"
        elif (kind in ("if", "elif")
              and re.fullmatch(r"\(?\s*(?:0|false)\s*\)?", cond)):
            state = "zero"
        if kind in ("if", "ifdef", "ifndef"):
            stack.append(state)
        elif kind in ("elif", "else") and stack:
            if stack[-1] in ("ndebug", "else"):
                stack[-1] = "else"
            elif stack[-1] == "unknown" or state == "unknown":
                stack[-1] = "unknown"
            else:
                stack[-1] = state if kind == "elif" else None
        elif kind == "endif" and stack:
            stack.pop()
    for bad, why in (("zero", "#if 0"),
                     ("else", "the #else of #ifndef DEBUG"),
                     ("unknown", "a condition on DEBUG of another form")):
        if bad in stack:
            raise ValueError("registration under " + why)
    return "debug" in stack


def plugins(repo, tag, config):
    """Returns the plug-ins of the release build at tag.

    Args:
        repo: the repository.
        tag: the release tag.
        config: the configuration.

    Returns:
        {identifier: highest major}.
    """
    tree = repo.git("ls-tree", "-r", "--name-only", tag).splitlines()
    cpp = [f for f in tree if f.endswith(".cpp")]
    make = config.get("make", {})
    makefiles = make.get("makefiles", [])
    present = [m for m in makefiles if m in tree]
    if makefiles and present == makefiles:  # a release built with make
        sources = []
        for m in makefiles:
            sources += makefile_sources(repo, tag, cpp, m,
                                        make.get("conditions", {}))
    elif present:
        fail("%s: some Makefiles of the configuration are missing: %s"
             % (tag, " ".join(m for m in makefiles if m not in present)))
    elif "cmake_target" in config:
        sources = cmake_target_sources(repo, tag, tree,
                                       config["cmake_target"])
    elif "cmake_plugin_function" in config:
        sources = cmake_function_sources(repo, tag, cpp,
                                         config["cmake_plugin_function"])
    else:
        fail("%s: none of the Makefiles of the configuration, and no CMake"
             " configuration" % tag)
    return scan(repo, tag, tree, sorted(set(sources)))


def scan(repo, tag, tree, sources):
    """Returns the factory registrations in sources, at tag.

    Exits with an error on a registration that it cannot classify (under
    "#if 0", in the #else of "#ifndef DEBUG", or under a condition on DEBUG of
    another form), a declaration that it cannot find or evaluate, or an
    identifier that is not a string or a major that is not an integer.

    Args:
        repo: the repository.
        tag: the release tag.
        tree: the files of the tree at tag.
        sources: the source files to scan.

    Returns:
        {identifier: highest major}.
    """
    majors = {}
    for path in sources:
        src = Source(repo, tag, path, tree)
        for m in re.finditer(
                r"\bmRegisterPluginFactoryInstance\s*\(\s*(\w+)\s*\)",
                src.text):
            name = m.group(1)
            try:
                if debug_only(src.text, m.start()):
                    continue
            except ValueError as e:
                fail("%s:%s: %s: %s" % (tag, path, name, e))
            # "[static] Factory p(identifier, major, minor);", or a versioned
            # factory (mDeclarePluginFactoryVersioned):
            # "[static] Factory<major> p(identifier, minor);"
            decl = list(re.finditer(
                r"^\s*(?:static\s+)?[\w:]+\s*(?:<([^;(]*)>)?\s*"
                r"\b%s\s*\(([^;]*)\)\s*;" % name,
                src.text[:m.start()], re.M))
            if not decl:
                fail("%s:%s: no declaration of %s" % (tag, path, name))
            targs, args = decl[-1].group(1), split_args(decl[-1].group(2))
            try:
                pid = src.value(args[0])
                major = src.value(args[1] if len(args) == 3
                                  else split_args(targs or "")[-1])
            except (ValueError, IndexError) as e:
                fail("%s:%s: %s: %s" % (tag, path, name, e))
            if not isinstance(pid, str) or not isinstance(major, int):
                fail("%s:%s: %s: bad identifier or major %r %r"
                     % (tag, path, name, pid, major))
            majors[pid] = max(major, majors.get(pid, major))
    return majors


def split_args(text):
    """Splits text at its top-level commas.

    Args:
        text: the arguments of a call or template, without the brackets.

    Returns:
        The list of arguments (commas in parentheses or strings are kept).
    """
    args, depth, cur = [], 0, ""
    for tok in re.findall(r'"(?:\\.|[^"\\])*"|[(),]|[^"(),]+', text):
        if tok == "," and depth == 0:
            args.append(cur)
            cur = ""
            continue
        depth += {"(": 1, ")": -1}.get(tok, 0)
        cur += tok
    return args + [cur]


def main(argv):
    """Prints the file for the tag of the command line, or the default tag.

    Args:
        argv: the command-line arguments, without the program name.
    """
    if not 1 <= len(argv) <= 2 or any(a.startswith("-") for a in argv):
        fail("usage: released-versions.py CONFIG [TAG]")
    try:
        with open(argv[0], encoding="utf-8") as f:
            config = json.load(f)
    except (OSError, ValueError) as e:
        fail("%s: %s" % (argv[0], e))
    if not isinstance(config.get("tag_prefix"), str):
        fail("%s: no \"tag_prefix\"" % argv[0])
    try:
        top = subprocess.run(
            ("git", "-C", os.path.dirname(os.path.abspath(argv[0])),
             "rev-parse", "--show-toplevel"), check=True, capture_output=True,
            text=True).stdout.strip()
    except subprocess.CalledProcessError:
        fail("%s is not in a git work tree" % argv[0])
    repo = Repo(top)
    tag = argv[1] if len(argv) == 2 else default_tag(repo,
                                                       config["tag_prefix"])
    if subprocess.run(("git", "-C", top, "rev-parse", "--verify", "--quiet",
                       tag + "^{commit}"),
                      capture_output=True).returncode != 0:
        fail("no tag %s (git fetch --tags)" % tag)
    majors = plugins(repo, tag, config)
    date = repo.git("log", "-1", "--format=%cs", tag).strip()
    sys.stdout.reconfigure(newline="\n")
    print("# release %s %s" % (tag, date))
    for line in config.get("header", []):
        print(line)
    for pid in sorted(majors):
        print("%s %d" % (pid, majors[pid]))


if __name__ == "__main__":
    main(sys.argv[1:])
