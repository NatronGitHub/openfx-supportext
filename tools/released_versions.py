#!/usr/bin/env python3
"""Prints the plug-in majors of a release, for the major check of a repository.

For each plug-in identifier that a release shipped, the highest major that the
release registered. The calling repository checks its plug-ins against this
list: no major is more than 1 above the release's, and a plug-in that the
release did not ship is major 1. A saved project needs at most one new major
per release cycle (an incompatible change), and an unreleased major changes in
place.

Usage:

    released_versions.py CONFIG [TAG] > tests/released-versions.txt
    released_versions.py check VERSIONS PLUGINS [REPO]
    released_versions.py --help

The first form writes the file, and "check" reads it (below). A CONFIG file
named "check" is given as ./check.

CONFIG is a JSON file of the calling repository (the repository is the git
work tree that contains it). TAG is the release tag; by default, the newest
<tag_prefix>X.Y.Z tag that is an ancestor of HEAD (release candidates and
betas, <tag_prefix>X.Y.Z-*, are not releases). The tag must be fetched.

The output is a line "# release TAG DATE" (the commit date of the tag), the
"header" lines of CONFIG, then one line "identifier major" per plug-in, sorted.
For "check", the first "header" line is "# bundles BUNDLE...", the bundles
(BUNDLE.ofx.bundle) that the release shipped; no other "header" line starts
with "# release " or "# bundles ".

"check" checks the plug-ins of PLUGINS against VERSIONS, a file of the first
form. Only the plug-ins of the release's bundles are checked: a plug-in that
the release shipped may be at most 1 above its highest major in the release,
and one that it did not ship must be major 1. It prints a "FAIL" line for each
other plug-in and a "majors: ..." summary, then a warning if a <prefix>X.Y.Z
release newer than that of VERSIONS is merged into HEAD of REPO (by default,
the directory of VERSIONS), the prefix being that of the tag of VERSIONS;
without git or tags, there is no warning.

PLUGINS has one line "bundle identifier major" per plug-in of the build being
checked, such as openfx-misc's smoketest.sh writes from the plug-ins that
ofxload lists in each bundle.

The exit status of "check" is:
- 0: every major is allowed;
- 3: a major is not allowed;
- 2, with a "FAIL" line: VERSIONS is malformed. Line 1 or line 2 is not as
  above, a later line starts with "# release " or "# bundles ", a line that
  does not start with "#" (a comment) is not "identifier major", or two lines
  have the same identifier;
- 1, with an error: a file cannot be read, or a line of PLUGINS is not
  "bundle identifier major".

A script that needs the release of VERSIONS, such as smoketest's check that
another file names the same release, imports this module from the tools/
directory and calls read_versions(VERSIONS), whose first value is the release
tag.

CONFIG has "tag_prefix", and "make" or one CMake section ("cmake_target",
"cmake_plugin_function" or "cmake_sources"), or both "make" and one CMake
section. A release whose tree has every Makefile of "make" is read
from them, any other release from the CMake section; a tree with only some of
the Makefiles is an error. The keys, which are all required unless a default
is given:
- "tag_prefix" (string): the prefix of the release tags, such as "Natron-".
- "header" (list of strings, default none): the comment lines printed after
  the "# release" line. None starts with "# release ", and only the first may
  start with "# bundles ".
- "make": the releases built with make:
  - "makefiles" (list of paths): the Makefiles, whose PLUGINOBJECTS are the
    objects of the release build. A word $(NAME) or ${NAME} of PLUGINOBJECTS
    is the value of NAME, which the Makefile assigns once, with "=" or ":=",
    outside its conditionals, to words without a variable. This is not a
    Makefile interpreter: that is all the expansion there is;
  - "conditions" (object, default none): for each Makefile conditional line
    (ifeq, ifneq, ifdef, ifndef), without its spaces and its comment, whether
    the release build had it on (true or false).
- "cmake_target": a target that add_ofx_plugin(TARGET ${SOURCES}) of openfx's
  cmake/OpenFX.cmake builds:
  - "file" (path): the CMake file;
  - "target" (string): the target;
  - "conditions" (object, default none): for each if() or elseif()
    condition, its spaces collapsed, whether the release build has it on.
  The sources are those of the variable SOURCES (set(SOURCES ...) and
  list(APPEND SOURCES ...)), and those of the object libraries
  (add_library(NAME OBJECT ...)) that target_link_libraries(TARGET ...) links.
- "cmake_plugin_function": a table of plug-in directories, one call of a
  CMake function per plug-in:
  - "file" (path): the CMake file of the table;
  - "function" (string): the function;
  - "skip" (string, default none): a word that leaves the call out, such as
    DEBUG_ONLY;
  - "dirs" (list of directories, default none): more plug-in directories.
  The sources are the .cpp files directly in the directory of each call, which
  is the word after its DIR keyword or else its first word, and the .cpp files
  after its SOURCES keyword.
- "cmake_sources": every .cpp file of the tree that a CMake file names, for a
  file that lists the plug-in sources in variables of its own (such as
  openfx-io's set(_io_src_OCIO ...)):
  - "file" (path): the CMake file;
  - "exclude" (list of directories, default none): the directories whose
    files are left out, such as tests/.
  Each word that ends with .cpp, in any command but message(), is a path
  relative to the directory of the file, whatever if() it is under: the
  release build is taken to have every option on. ${CMAKE_CURRENT_SOURCE_DIR}/
  at its start is that directory; a word with any other variable is left out
  (a generated file, or one outside the tree).

The sources are read at the tag (git show), without building them. In them,
each mRegisterPluginFactoryInstance(p) and the declaration of p,
"Factory p(identifier, major, minor);" or, for a versioned factory
(mDeclarePluginFactoryVersioned), "Factory<major> p(identifier, minor);",
whose identifier and major are literals or macros (#define in the source or in
the headers of the repository that it includes). Registrations inside
"#ifdef DEBUG" blocks (debug builds only) are left out.

It never guesses about the plug-ins, except that "cmake_sources" takes every
option of the release build as on. It stops with an error on:
- a Makefile or CMake construct that it does not follow: a PLUGINOBJECTS
  assignment other than "=" and "+=", a variable in PLUGINOBJECTS other than
  those above, a variable in the sources of the other CMake sections,
  "else ifeq", text after else or endif, unbalanced conditionals or
  parentheses, a list() operation on SOURCES other than
  APPEND, a source command in a function(), macro(), foreach() or while()
  body, any other command that names SOURCES (or a quoted "SOURCES"), a
  change to SOURCES after add_ofx_plugin(), sources after a top-level
  return(), a call of the table's function under if() or in a body, or with
  a quoted word, and sources of the target other than ${SOURCES} and its
  object libraries (target_sources() on the target or on a linked object
  library);
- sources under a Makefile or CMake condition that is not in CONFIG
  ("cmake_sources" reads no condition);
- a .cpp file of the CMake sources that is neither in the tree nor in a
  submodule;
- a declaration that it cannot evaluate, a macro with two different
  definitions, or a registration under "#if 0", in the #else of "#ifndef
  DEBUG", or under a condition on DEBUG other than "#ifdef DEBUG", "#if
  defined(DEBUG)" and their negations (and the #else of "#ifdef DEBUG"); any
  other #if condition is taken as compiled;
- no plug-in at all.
It reads only the one CMake file of the configuration: it does not follow
include() or add_subdirectory(), and it does not read the libraries other than
OBJECT ones that the target links (such as those of the submodules).
The objects of PLUGINOBJECTS that match no .cpp file of the tree, and the .cpp
files of the sources that are in a submodule, are those of the submodules,
which have no plug-in: they are left out.
"""

import io
import json
import os
import posixpath
import re
import subprocess
import sys
import typing

PROG = "released_versions.py"

# the keys of each section of the configuration: {key: (type, required)}
SCHEMA = {
    None: {"tag_prefix": (str, True), "header": (list, False),
           "make": (dict, False), "cmake_target": (dict, False),
           "cmake_plugin_function": (dict, False),
           "cmake_sources": (dict, False)},
    "make": {"makefiles": (list, True), "conditions": (dict, False)},
    "cmake_target": {"file": (str, True), "target": (str, True),
                     "conditions": (dict, False)},
    "cmake_plugin_function": {"file": (str, True), "function": (str, True),
                              "skip": (str, False), "dirs": (list, False)},
    "cmake_sources": {"file": (str, True), "exclude": (list, False)},
}
# the sections that read the sources of a CMake release
CMAKE_SECTIONS = ("cmake_target", "cmake_plugin_function", "cmake_sources")
TYPE_NAMES = {str: "a string", list: "a list", dict: "an object"}
# the CMake commands whose bodies do not run where they are written, and the
# commands that end them
BODIES = {"function": "endfunction", "macro": "endmacro",
          "foreach": "endforeach", "while": "endwhile"}
CMAKE_SPACE = re.compile(r"\s*")
CMAKE_COMMAND = re.compile(r"([A-Za-z_]\w*)[ \t]*\(")
CMAKE_STRING = re.compile(r'"(?:\\.|[^"\\])*"', re.S)
CMAKE_WORD = re.compile(r'(?:\\.|[^\s()#"\\])+')
CMAKE_BRACKET = re.compile(r"\[(=*)\[")
# the first two lines of a released-versions file: the release, which main()
# writes, and the bundles that it shipped, the first "header" line
RELEASE_LINE = "# release "
BUNDLES_LINE = "# bundles "
# the release tags, after their prefix
RELEASE_VERSION = r"\d+\.\d+\.\d+"
# a plug-in major, in a released-versions file and in the plug-ins of "check"
MAJOR = re.compile(r"[0-9]+")


def fail(msg: str) -> typing.NoReturn:
    """Exits with an error message.

    Args:
        msg: the message, without the program name.
    """
    sys.exit("%s: %s" % (PROG, msg))


def check_section(obj, section, where):
    """Exits with an error if a section of the configuration is not valid.

    Args:
        obj: the section.
        section: its key in SCHEMA.
        where: the file and section, for the messages.
    """
    if not isinstance(obj, dict):
        fail("%s: not an object" % where)
    for key in obj:
        if key not in SCHEMA[section]:
            fail("%s: unknown key %r" % (where, key))
    for key, (kind, required) in SCHEMA[section].items():
        if key not in obj:
            if required:
                fail("%s: no %r" % (where, key))
        elif not isinstance(obj[key], kind):
            fail("%s: %r is not %s" % (where, key, TYPE_NAMES[kind]))
        elif kind is list and not all(isinstance(v, str) for v in obj[key]):
            fail("%s: %r is not a list of strings" % (where, key))
        elif key == "conditions" and not all(isinstance(v, bool)
                                             for v in obj[key].values()):
            fail("%s: the values of %r are not true or false" % (where, key))


def check_config(config, name):
    """Exits with an error if the configuration is not valid.

    Args:
        config: the parsed JSON configuration.
        name: the configuration file, for the messages.
    """
    check_section(config, None, name)
    for section in ("make",) + CMAKE_SECTIONS:
        if section in config:
            check_section(config[section], section,
                          "%s: %s" % (name, section))
    if "make" in config and not config["make"]["makefiles"]:
        fail("%s: make: 'makefiles' is empty" % name)
    cmake = [s for s in CMAKE_SECTIONS if s in config]
    if len(cmake) > 1:
        fail("%s: both %r and %r" % (name, cmake[0], cmake[1]))
    if "make" not in config and not cmake:
        fail("%s: no 'make', 'cmake_target', 'cmake_plugin_function' or"
             " 'cmake_sources'" % name)
    for num, line in enumerate(config.get("header", [])):
        # only the release line and the first header line name the release
        # and the bundles (read_versions())
        starts = (RELEASE_LINE, BUNDLES_LINE) if num else (RELEASE_LINE,)
        if line.startswith(starts):
            fail("%s: header line %d starts with %r"
                 % (name, num + 1, line[:10]))


class Repo:
    """A git repository.

    Attributes:
        top: the directory where git runs.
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
        """Returns the text of a file at a tag.

        Exits with an error if the file is not in the tree at the tag.

        Args:
            tag: the tag.
            path: the path of the file in the repository.
        """
        try:
            return self.git("show", "%s:%s" % (tag, path))
        except subprocess.CalledProcessError:
            fail("%s: %s is not in the tree" % (tag, path))


def version(tag, prefix):
    """Returns the version tuple (X, Y, Z) of a <prefix>X.Y.Z tag.

    Args:
        tag: the tag.
        prefix: its prefix.
    """
    return tuple(int(x) for x in tag[len(prefix):].split("."))


def release_tags(repo, prefix):
    """Returns the <prefix>X.Y.Z tags that are ancestors of HEAD.

    Release candidates and betas (<prefix>X.Y.Z-*) are not releases.

    Args:
        repo: the repository.
        prefix: the prefix of the release tags.

    Raises:
        OSError: git cannot run.
        subprocess.CalledProcessError: git fails.
    """
    return [t for t in repo.git("tag", "--merged", "HEAD", "--list",
                                prefix + "*").split()
            if re.fullmatch(re.escape(prefix) + RELEASE_VERSION, t)]


def default_tag(repo, prefix):
    """Returns the newest <prefix>X.Y.Z tag that is an ancestor of HEAD.

    Release candidates and betas (<prefix>X.Y.Z-*) are not releases. Exits with
    an error if there is no such tag.

    Args:
        repo: the repository.
        prefix: the prefix of the release tags.
    """
    tags = release_tags(repo, prefix)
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

    Args:
        text: the C++ source text.
    """
    return re.sub(r"(?<!\w)(?:u8|[uUL])?'(?:\\.|[^'\\\n])+'"
                  r"|\"(?:\\.|[^\"\\])*\""
                  r"|//[^\n]*|/\*.*?\*/",
                  _keep_literal, text, flags=re.S)


def makefile_lines(text):
    """Returns the logical lines of a Makefile, without their comments.

    Args:
        text: the Makefile.

    Returns:
        A list of (line number of its first line, logical line): the lines
        joined at their backslash-newlines, without their "#" comments.
    """
    out, start, cur = [], 1, ""
    for n, line in enumerate(text.split("\n"), 1):
        if not cur:
            start = n
        if line.endswith("\\"):
            cur += line[:-1] + " "
            continue
        out.append((start, (cur + line).split("#", 1)[0].rstrip()))
        cur = ""
    return out


def makefile_sources(repo, tag, cpp, makefile, conditions):
    """Returns the .cpp files of the PLUGINOBJECTS that a Makefile builds.

    A word $(NAME) or ${NAME} of PLUGINOBJECTS is the value of NAME, which
    must be assigned once in the Makefile, with "=" or ":=", outside the
    conditionals, to words without a variable. That is all the expansion
    there is: no other variable, function or reference form.

    Exits with an error on a construct that it does not follow (see the
    module docstring), on PLUGINOBJECTS under a condition that is not in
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
    objs = []  # (where, word) of PLUGINOBJECTS
    # {variable: [(where, operator, whether under a conditional, words)]}
    assigned = {}
    stack = []  # whether each open conditional is on (None: unknown)
    for n, line in makefile_lines(repo.show(tag, makefile)):
        where = "%s:%s:%d" % (tag, makefile, n)
        words = line.split()
        if not words:
            continue
        if re.match(r"(?:ifeq|ifneq|ifdef|ifndef)\b", words[0]):
            stack.append(conditions.get("".join(words)))
        elif words[0] in ("else", "endif"):
            if len(words) > 1:
                fail("%s: %r is not supported" % (where, line.strip()))
            if not stack:
                fail("%s: %s without a conditional" % (where, words[0]))
            if words[0] == "endif":
                stack.pop()
            elif stack[-1] is not None:
                stack[-1] = not stack[-1]
        elif re.match(r"\s*(?:override\s+|export\s+)?PLUGINOBJECTS\b", line):
            m = re.match(r"\s*PLUGINOBJECTS\s*(\+?=)(.*)$", line)
            if not m:
                fail("%s: a PLUGINOBJECTS assignment other than = and +="
                     % where)
            if None in stack:
                fail("%s: PLUGINOBJECTS under a condition that is not in"
                     " the configuration" % where)
            if all(stack):
                if m.group(1) == "=":
                    objs = []
                objs += [(where, w) for w in m.group(2).split()]
        else:
            m = re.match(r"\s*([A-Za-z_]\w*)\s*(:?=|\+=|\?=|!=)(.*)$", line)
            if m:
                assigned.setdefault(m.group(1), []).append(
                    (where, m.group(2), bool(stack), m.group(3).split()))
    if stack:
        fail("%s:%s: a conditional without endif" % (tag, makefile))
    stems = []
    for where, w in objs:
        if "$" in w:
            # PLUGINOBJECTS is expanded when it is used, after the whole
            # Makefile is read: NAME may be assigned after this line
            m = re.fullmatch(r"\$(?:\((\w+)\)|\{(\w+)\})", w)
            name = (m.group(1) or m.group(2)) if m else None
            defs = assigned.get(name, [])
            if (not name or len(defs) != 1 or defs[0][1] not in ("=", ":=")
                    or defs[0][2] or any("$" in v for v in defs[0][3])):
                fail("%s: the variable %s in PLUGINOBJECTS is not assigned"
                     " once, with = or :=, outside the conditionals, to"
                     " words without a variable" % (where, w))
            words = defs[0][3]
        else:
            words = [w]
        stems += [v[:-2] for v in words if v.endswith(".o")]
    by_stem = {}
    for f in cpp:
        by_stem.setdefault(posixpath.basename(f)[:-4], []).append(f)
    for s in stems:
        if len(by_stem.get(s, [])) > 1:
            fail("%s: %s.o matches %s" % (tag, s, " ".join(by_stem[s])))
    return [f for s in stems for f in by_stem.get(s, [])]


def cmake_commands(text, where):
    """Splits a CMake file into its commands.

    Exits with an error on an unterminated string, bracket argument or bracket
    comment, unbalanced parentheses, or text that is not a command.

    Args:
        text: the CMake file.
        where: the tag and path, for the messages.

    Returns:
        A list of (line number, lowercase command name, arguments, condition
        text). The arguments are the words, quoted ones with their quotes,
        bracket arguments with their brackets, and the nested "(" and ")";
        the condition text is the arguments joined with single spaces,
        without a space after "(" or before ")".
    """
    def line(p):
        return text.count("\n", 0, p) + 1

    def comment_end(p):
        """Returns the end of the comment at p (text[p] == "#")."""
        m = CMAKE_BRACKET.match(text, p + 1)
        if m:
            end = text.find("]%s]" % m.group(1), m.end())
            if end < 0:
                fail("%s:%d: an unterminated bracket comment"
                     % (where, line(p)))
            return end + len(m.group(1)) + 2
        end = text.find("\n", p)
        return len(text) if end < 0 else end

    def skip_space(p):
        """Returns the end of the white space at p."""
        m = CMAKE_SPACE.match(text, p)
        if m is None:
            fail("%s:%d: cannot read the file" % (where, line(p)))
        return m.end()

    out, pos = [], 0
    while True:
        pos = skip_space(pos)
        if pos >= len(text):
            return out
        if text[pos] == "#":
            pos = comment_end(pos)
            continue
        m = CMAKE_COMMAND.match(text, pos)
        if not m:
            fail("%s:%d: not a command" % (where, line(pos)))
        start, name, pos = pos, m.group(1).lower(), m.end()
        args, depth = [], 1
        while True:
            pos = skip_space(pos)
            if pos >= len(text):
                fail("%s:%d: unbalanced parentheses" % (where, line(start)))
            c = text[pos]
            if c == "#":
                pos = comment_end(pos)
                continue
            if c in "()":
                depth += 1 if c == "(" else -1
                pos += 1
                if depth == 0:
                    break
                args.append(c)
                continue
            m = CMAKE_BRACKET.match(text, pos)
            if m:  # a bracket argument: literal text, no commands
                end = text.find("]%s]" % m.group(1), m.end())
                if end < 0:
                    fail("%s:%d: an unterminated bracket argument"
                         % (where, line(pos)))
                end += len(m.group(1)) + 2
                args.append(text[pos:end])
                pos = end
                continue
            m = (CMAKE_STRING if c == '"' else CMAKE_WORD).match(text, pos)
            if not m:
                fail("%s:%d: an unterminated string" % (where, line(pos)))
            args.append(m.group(0))
            pos = m.end()
        cond = " ".join(args).replace("( ", "(").replace(" )", ")")
        out.append((line(start), name, args, cond))


def cmake_target_sources(repo, tag, tree, conf):
    """Returns the .cpp files of a CMake add_ofx_plugin() target.

    Exits with an error on a construct that it does not follow (see the
    module docstring), on a source command under an if() condition that is
    not in the configuration, or on a .cpp file that is neither in the tree
    nor in a submodule.

    Args:
        repo: the repository.
        tag: the release tag.
        tree: the files of the tree at tag.
        conf: the "cmake_target" configuration.

    Returns:
        The .cpp files of the target that are in the tree.
    """
    path, target = conf["file"], conf["target"]
    conditions = conf.get("conditions", {})
    sources, objects, linked, plugin = [], {}, [], False
    extended = {}  # {library: where} of target_sources() on other targets
    returned = None  # where a return() is outside a body
    # the open blocks: ["if", whether the branch is on (None: unknown),
    # whether a branch was on], or [a command of BODIES]
    stack = []
    for n, cmd, a, cond in cmake_commands(repo.show(tag, path),
                                          "%s:%s" % (tag, path)):
        where = "%s:%s:%d" % (tag, path, n)
        if cmd == "if":
            on = conditions.get(cond)
            stack.append(["if", on, bool(on)])
        elif cmd in ("elseif", "else"):
            if not stack or stack[-1][0] != "if":
                fail("%s: %s() without if()" % (where, cmd))
            _, on, done = stack[-1]
            if on is None:
                pass  # an unknown chain stays unknown
            elif done:
                on = False
            elif cmd == "elseif":
                on = conditions.get(cond)
            else:
                on = True
            stack[-1] = ["if", on, done or bool(on)]
        elif cmd == "endif" or cmd in BODIES.values():
            opener = "if" if cmd == "endif" else [
                k for k, v in BODIES.items() if v == cmd][0]
            if not stack or stack[-1][0] != opener:
                fail("%s: %s() without %s()" % (where, cmd, opener))
            stack.pop()
        elif cmd in BODIES:
            stack.append([cmd])
        elif '"SOURCES"' in a:
            fail("%s: %s() with a quoted \"SOURCES\" is not supported"
                 % (where, cmd))
        elif cmd == "return":
            if not any(b[0] in BODIES for b in stack):
                returned = returned or where
        elif cmd == "target_sources" and a[:1] != [target]:
            extended.setdefault(a[0] if a else "", where)
        elif "SOURCES" in a and cmd not in ("set", "list", "add_ofx_plugin"):
            fail("%s: %s() names SOURCES: not supported" % (where, cmd))
        elif ((cmd == "set" and a[:1] == ["SOURCES"])
              or (cmd == "list" and a[1:2] == ["SOURCES"])
              or (cmd == "add_library" and a[1:2] == ["OBJECT"])
              or (cmd in ("target_link_libraries", "target_sources",
                          "add_ofx_plugin") and a[:1] == [target])):
            if any(b[0] in BODIES for b in stack):
                fail("%s: %s() in a function(), macro(), foreach() or"
                     " while() body" % (where, cmd))
            if cmd == "target_sources" or (
                    cmd == "add_ofx_plugin"
                    and ("${SOURCES}" not in a
                         or any(w.endswith(".cpp") for w in a))):
                fail("%s: %s(%s): the sources of %s are not only ${SOURCES}"
                     " and its object libraries"
                     % (where, cmd, " ".join(a), target))
            if returned:
                fail("%s: %s() after the return() at %s" % (where, cmd,
                                                            returned))
            if plugin and cmd in ("set", "list"):
                fail("%s: SOURCES changed after add_ofx_plugin(%s)"
                     % (where, target))
            if cmd == "list" and a[0] != "APPEND":
                fail("%s: list(%s SOURCES) is not supported" % (where, a[0]))
            ifs = [b[1] for b in stack]
            if None in ifs:
                fail("%s: %s() under a condition that is not in the"
                     " configuration" % (where, cmd))
            if not all(ifs):
                continue
            words = a[2:] if cmd in ("list", "add_library") else a[1:]
            if cmd == "add_ofx_plugin":
                plugin = True
            elif cmd == "target_link_libraries":
                linked += words
            elif cmd == "add_library":
                objects[a[0]] = (where, words)
            else:
                if cmd == "set":
                    if words[:1] == ["${SOURCES}"]:
                        words = words[1:]
                    else:
                        sources = []
                for w in words:
                    if "$" in w or w in ("CACHE", "PARENT_SCOPE"):
                        fail("%s: %r in SOURCES is not supported"
                             % (where, w))
                sources += words
    if stack:
        fail("%s:%s: %s() without its end" % (tag, path, stack[-1][0]))
    if not plugin:
        fail("%s:%s: no add_ofx_plugin(%s ${SOURCES})" % (tag, path, target))
    for name in linked:
        if name in extended:
            fail("%s: target_sources() on %s, which %s links"
                 % (extended[name], name, target))
        if name in objects:
            where, words = objects[name]
            if any("$" in w for w in words):
                fail("%s: a variable in the sources of %s" % (where, name))
            sources += words
    cpp = []
    for f in (w.strip('"') for w in sources):
        if not f.endswith(".cpp"):
            continue
        if f in tree:
            cpp.append(f)
        elif not any(f.startswith(d + "/") for d in tree):
            fail("%s:%s: %s is not in the tree" % (tag, path, f))
    return cpp


def cmake_function_sources(repo, tag, cpp, conf):
    """Returns the .cpp files of the plug-in directories of a CMake function.

    Exits with an error on a call under if() or in a function(), macro(),
    foreach() or while() body, on a call without a directory, or on a
    variable or a quoted word in it.

    Args:
        repo: the repository.
        tag: the release tag.
        cpp: the .cpp files of the tree at tag.
        conf: the "cmake_plugin_function" configuration.

    Returns:
        The paths in cpp that are directly in a directory of a call without
        the "skip" word (or listed after its SOURCES), or in "dirs".
    """
    path, func = conf["file"], conf["function"].lower()
    dirs = [d.rstrip("/") + "/" for d in conf.get("dirs", [])]
    skip = conf.get("skip")
    depth = 0
    for n, cmd, words, _ in cmake_commands(repo.show(tag, path),
                                           "%s:%s" % (tag, path)):
        where = "%s:%s:%d" % (tag, path, n)
        if cmd == "if" or cmd in BODIES:
            depth += 1
        elif cmd == "endif" or cmd in BODIES.values():
            depth -= 1
        if cmd != func:
            continue
        if depth:
            fail("%s: %s() under if() or in a body" % (where, cmd))
        if skip and skip in words:
            continue
        if not words or words[-1] == "DIR":
            fail("%s: %s() without a directory" % (where, cmd))
        d = words[words.index("DIR") + 1] if "DIR" in words else words[0]
        extra = []
        if "SOURCES" in words:
            extra = [w for w in words[words.index("SOURCES") + 1:]
                     if w.endswith(".cpp")]
        if any("$" in w for w in [d] + extra):
            fail("%s: a variable in %s()" % (where, cmd))
        if any('"' in w for w in words):
            fail("%s: a quoted word in %s()" % (where, cmd))
        dirs.append(d.rstrip("/") + "/")
        dirs += extra
    return [f for f in cpp
            if any(f == d or (f.startswith(d) and "/" not in f[len(d):])
                   for d in dirs)]


def cmake_named_sources(repo, tag, tree, conf):
    """Returns the .cpp files of the tree that a CMake file names.

    Every word of the file's commands (but message()) that ends with .cpp,
    its quotes removed, is a path relative to the directory of the file,
    whatever if() it is under: the release build is taken to have every
    option on. ${CMAKE_CURRENT_SOURCE_DIR}/ at the start of a word is that
    directory; a word with any other variable is left out (a generated file,
    or one outside the tree). Exits with an error on a word without a
    variable that is neither in the tree nor in a submodule.

    Args:
        repo: the repository.
        tag: the release tag.
        tree: the files of the tree at tag.
        conf: the "cmake_sources" configuration.

    Returns:
        The .cpp files of the tree that the file names, outside the
        directories of "exclude".
    """
    path = conf["file"]
    top = posixpath.dirname(path)
    exclude = [d.rstrip("/") + "/" for d in conf.get("exclude", [])]
    cpp = []
    for n, cmd, args, _ in cmake_commands(repo.show(tag, path),
                                          "%s:%s" % (tag, path)):
        if cmd == "message":
            continue
        for w in args:
            # cmake_commands() keeps a quoted argument whole, quotes included
            w = w[1:-1] if w[:1] == '"' else w
            if not w.endswith(".cpp"):
                continue
            if w.startswith("${CMAKE_CURRENT_SOURCE_DIR}/"):
                w = w[len("${CMAKE_CURRENT_SOURCE_DIR}/"):]
            if "$" in w:
                continue
            f = posixpath.normpath(posixpath.join(top, w))
            if any(f.startswith(d) for d in exclude):
                continue
            if f in tree:
                cpp.append(f)
            elif not any(f.startswith(d + "/") for d in tree):
                fail("%s:%s:%d: %s is not in the tree" % (tag, path, n, f))
    return cpp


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

        Args:
            repo: the repository.
            tag: the release tag.
            path: the path of the source file.
            tree: the files of the tree at tag.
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
            inc = posixpath.normpath(posixpath.join(posixpath.dirname(path),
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
            if ((kind == "ifdef" and cond == "DEBUG")
                    or (kind == "if" and re.fullmatch(defined, cond))):
                state = "debug"
            elif ((kind == "ifndef" and cond == "DEBUG")
                  or (kind == "if"
                      and re.fullmatch(r"!\s*" + defined, cond))):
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

    The sources are those of the Makefiles of "make" when the tree at tag has
    all of them, else those of the CMake section. Exits with an error when
    only some of the Makefiles are there, or when there is no plug-in.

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
    elif "cmake_sources" in config:
        sources = cmake_named_sources(repo, tag, tree,
                                      config["cmake_sources"])
    else:
        fail("%s: none of the Makefiles of the configuration, and no CMake"
             " section" % tag)
    majors = scan(repo, tag, tree, sorted(set(sources)))
    if not majors:
        fail("%s: no plug-in" % tag)
    return majors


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


def read_versions(path):
    """Reads a released-versions file, as main() writes it.

    Line 1 is "# release TAG DATE", line 2 "# bundles BUNDLE...", then come
    "identifier major" lines, one per identifier. No later line starts with
    "# release " or "# bundles "; any other line that starts with "#" is a
    comment.

    Args:
        path: the file.

    Returns:
        (release, bundles, majors): the release tag, the set of the bundles
        that the release shipped, and the {identifier: major} of the release.

    Raises:
        OSError: the file cannot be read.
        ValueError: the file is malformed; the message says where.
    """
    release, bundles, majors = None, None, {}
    with open(path, encoding="utf-8") as f:
        for num, line in enumerate(f, 1):
            words = line.split()
            if (num == 1 and line.startswith(RELEASE_LINE)
                    and len(words) >= 3):
                release = words[2]
            elif (num == 2 and line.startswith(BUNDLES_LINE)
                  and len(words) >= 3):
                bundles = set(words[2:])
            elif num > 2 and line.startswith((RELEASE_LINE, BUNDLES_LINE)):
                raise ValueError('%s:%d: "# release" or "# bundles" after'
                                 " line 2: %r"
                                 % (path, num, line.rstrip("\n")))
            elif words and not line.startswith("#"):
                if len(words) != 2 or not MAJOR.fullmatch(words[1]):
                    raise ValueError('%s:%d: expected "identifier major": %r'
                                     % (path, num, line.rstrip("\n")))
                if words[0] in majors:
                    raise ValueError("%s:%d: duplicate identifier %s"
                                     % (path, num, words[0]))
                majors[words[0]] = int(words[1])
    if release is None:
        raise ValueError('%s: line 1 is not "%s<tag> <date>"'
                         % (path, RELEASE_LINE))
    if bundles is None:
        raise ValueError('%s: line 2 is not "%s<bundle>..."'
                         % (path, BUNDLES_LINE))
    return release, bundles, majors


def newer_release(top, release):
    """Returns the newest release merged into HEAD if it is newer than release.

    The releases are the tags with the prefix of release. Returns None when
    there is none, when release is not a <prefix>X.Y.Z tag, or without git or
    tags (a shallow clone).

    Args:
        top: a directory of the repository.
        release: the release tag of the released-versions file.
    """
    m = re.fullmatch("(.*?)" + RELEASE_VERSION, release)
    if not m:
        return None
    prefix = m.group(1)
    try:
        tags = release_tags(Repo(top), prefix)
    except (OSError, subprocess.CalledProcessError):
        return None
    newest = max(tags, key=lambda t: version(t, prefix), default=None)
    if newest and version(newest, prefix) > version(release, prefix):
        return newest
    return None


def check(versions, plugins_path, top):
    """Checks the plug-in majors against a release, with the messages.

    Args:
        versions: the released-versions file.
        plugins_path: the plug-ins, one line "bundle identifier major" each.
        top: a directory of the repository, for the newer-release warning.

    Returns:
        The exit status: 0 when every major is allowed, 3 when one is not,
        2 when versions is malformed.

    Raises:
        SystemExit: with an error message (status 1), when a file cannot be
            read or a line of plugins_path is not "bundle identifier major".
    """
    try:
        release, bundles, majors = read_versions(versions)
    except OSError as e:
        fail("%s: %s" % (versions, e))
    except ValueError as e:
        print("FAIL  %s" % e)
        return 2
    try:
        with open(plugins_path, encoding="utf-8") as f:
            lines = f.read().splitlines()
    except OSError as e:
        fail("%s: %s" % (plugins_path, e))
    bad = 0
    for num, line in enumerate(lines, 1):
        words = line.split()
        if not words:
            continue
        if len(words) != 3 or not MAJOR.fullmatch(words[2]):
            fail('%s:%d: expected "bundle identifier major": %r'
                 % (plugins_path, num, line))
        bundle, pid, major = words
        if bundle not in bundles:
            continue
        if pid not in majors:
            if int(major) != 1:
                print("FAIL  %s v%s (%s.ofx.bundle): major %s (a plug-in not"
                      " in %s must be major 1)"
                      % (pid, major, bundle, major, release))
                bad += 1
        elif int(major) > majors[pid] + 1:
            print("FAIL  %s v%s (%s.ofx.bundle): major %s, at most %d (its"
                  " highest major in %s is %d)"
                  % (pid, major, bundle, major, majors[pid] + 1, release,
                     majors[pid]))
            bad += 1
    summary = ("%d major%s not allowed" % (bad, "" if bad == 1 else "s")
               if bad else "ok")
    print("majors: %s, against %s (tests/released-versions.txt)"
          % (summary, release))
    newest = newer_release(top, release)
    if newest:
        print("WARNING  majors baseline is %s but %s is released: regenerate"
              " tests/released-versions.txt" % (release, newest))
    return 3 if bad else 0


def main(argv):
    """Runs the mode of the command line (see the usage).

    Without a mode, prints the file for the tag of the command line, or the
    default tag.

    Args:
        argv: the command-line arguments, without the program name.

    Returns:
        The exit status.
    """
    if argv in (["-h"], ["--help"]):
        print(__doc__.strip())
        return 0
    if argv[:1] == ["check"] and 3 <= len(argv) <= 4:
        return check(argv[1], argv[2],
                     argv[3] if len(argv) == 4
                     else os.path.dirname(os.path.abspath(argv[1])))
    if (not 1 <= len(argv) <= 2 or argv[0] == "check"
            or any(a.startswith("-") for a in argv)):
        fail("usage: released_versions.py CONFIG [TAG] or"
             " released_versions.py check VERSIONS PLUGINS [REPO];"
             " --help for the details")
    try:
        with open(argv[0], encoding="utf-8") as f:
            config = json.load(f)
    except (OSError, ValueError) as e:
        fail("%s: %s" % (argv[0], e))
    check_config(config, argv[0])
    try:
        top = Repo(os.path.dirname(os.path.abspath(argv[0]))).git(
            "rev-parse", "--show-toplevel").strip()
    except subprocess.CalledProcessError:
        fail("%s is not in a git work tree" % argv[0])
    repo = Repo(top)
    tag = argv[1] if len(argv) == 2 else default_tag(repo,
                                                       config["tag_prefix"])
    try:
        repo.git("rev-parse", "--verify", "--quiet", tag + "^{commit}")
    except subprocess.CalledProcessError:
        fail("no tag %s (git fetch --tags)" % tag)
    majors = plugins(repo, tag, config)
    date = repo.git("log", "-1", "--format=%cs", tag).strip()
    if isinstance(sys.stdout, io.TextIOWrapper):
        sys.stdout.reconfigure(newline="\n")
    print("%s%s %s" % (RELEASE_LINE, tag, date))
    for line in config.get("header", []):
        print(line)
    for pid in sorted(majors):
        print("%s %d" % (pid, majors[pid]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
