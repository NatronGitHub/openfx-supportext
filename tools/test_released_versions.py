#!/usr/bin/env python3
"""Tests of released_versions.py.

The end-to-end tests run the tool on a small git repository made for them;
the parser tests give the parsers files of a fake repository.

Run: python3 -I tools/test_released_versions.py
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True  # no __pycache__ next to the tool
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import released_versions as rv  # pylint: disable=wrong-import-position

TOOL = os.path.join(HERE, "released_versions.py")

IDS_H = """\
#define kPluginA "org.test.A"
#define kMajorA 2
"""

A_CPP = """\
#include "ids.h"
// mRegisterPluginFactoryInstance(commented)
static AFactory p(kPluginA, kMajorA, 0);
mRegisterPluginFactoryInstance(p)
static VFactory<4> v4(kPrefix "V", 0);
mRegisterPluginFactoryInstance(v4)
static VFactory<3> v(kPrefix "V", 1);
mRegisterPluginFactoryInstance(v)
#ifdef DEBUG
static DFactory d("org.test.Debug", 1, 0);
mRegisterPluginFactoryInstance(d)
#endif
"""

PREFIX_H = '#define kPrefix "org.test."\n'

B_CPP = """\
static BFactory b("org.test.B", 1, 0);
mRegisterPluginFactoryInstance(b)
"""

MAKEFILE = """\
PLUGINOBJECTS = A.o
ifeq ($(WITH_B),ON) # B
PLUGINOBJECTS += \\
  B.o
endif # B
"""

CMAKELISTS = """\
set(SOURCES A/A.cpp)
if(WITH_B)
  list(APPEND SOURCES B/B.cpp)
endif()
add_ofx_plugin(Bundle ${SOURCES})
"""

PLUGINS_CMAKE = """\
myplugin(A)
myplugin(B DEBUG_ONLY)
"""


class FakeRepo:
    """A repository of files given as text, the same at every tag."""

    def __init__(self, files):
        self.files = files

    def show(self, tag, path):
        """Returns the text of path, as Repo.show()."""
        if path not in self.files:
            rv.fail("%s: %s is not in the tree" % (tag, path))
        return self.files[path]


class EndToEndTest(unittest.TestCase):
    """Runs the tool on a repository with make and CMake releases."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="relver-test.")
        cls.top = cls.tmp.name
        cls.git("init", "-q")
        cls.write("A/ids.h", IDS_H)
        cls.write("include/prefix.h", PREFIX_H)  # found through -I
        cls.write("A/A.cpp", '#include "prefix.h"\n' + A_CPP)
        cls.write("B/B.cpp", B_CPP)
        cls.write("Bundle/Makefile", MAKEFILE)
        cls.commit("Natron-1.0.0")
        cls.git("rm", "-q", "Bundle/Makefile")
        cls.write("CMakeLists.txt", CMAKELISTS)
        cls.write("cmake/Plugins.cmake", PLUGINS_CMAKE)
        cls.commit("Natron-1.1.0")
        cls.write("C.txt", "")
        cls.commit("Natron-1.2.0-rc1")

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    @classmethod
    def git(cls, *args):
        """Runs git in the test repository, without the user's settings."""
        subprocess.run(("git", "-C", cls.top, "-c", "user.name=t",
                        "-c", "user.email=t@t", "-c", "commit.gpgsign=false",
                        "-c", "tag.gpgsign=false") + args,
                       check=True, capture_output=True)

    @classmethod
    def write(cls, path, text):
        """Writes a file of the test repository."""
        os.makedirs(os.path.dirname(os.path.join(cls.top, path)),
                    exist_ok=True)
        with open(os.path.join(cls.top, path), "w", encoding="utf-8") as f:
            f.write(text)

    @classmethod
    def commit(cls, tag):
        """Commits every change and tags the commit."""
        cls.git("add", "-A")
        cls.git("commit", "-q", "-m", tag)
        cls.git("tag", tag)

    def run_tool(self, config, *args):
        """Runs the tool with config; returns (exit status, stdout, stderr)."""
        path = os.path.join(self.top, "config.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(config, f)
        p = subprocess.run((sys.executable, "-I", TOOL, path) + args,
                           capture_output=True, text=True, check=False)
        return p.returncode, p.stdout, p.stderr

    def body(self, out):
        """Returns the lines of out after its "# release" line."""
        lines = out.splitlines()
        self.assertRegex(lines[0], r"^# release Natron-\d+\.\d+\.\d+ "
                                   r"\d{4}-\d\d-\d\d$")
        return lines[1:]

    def config(self, **kw):
        """Returns the test configuration, with the keys of kw replaced."""
        c = {"tag_prefix": "Natron-", "header": ["# bundles Bundle"],
             "make": {"makefiles": ["Bundle/Makefile"],
                      "conditions": {"ifeq($(WITH_B),ON)": True}},
             "cmake_target": {"file": "CMakeLists.txt", "target": "Bundle",
                              "conditions": {"WITH_B": False}}}
        c.update(kw)
        return c

    def assert_fails(self, config, tag, message):
        """Checks that the tool stops with message, without a traceback."""
        rc, out, err = self.run_tool(config, tag)
        self.assertEqual((rc, out), (1, ""), err)
        self.assertIn(message, err)
        self.assertNotIn("Traceback", err)

    def test_make_release(self):
        rc, out, err = self.run_tool(self.config(), "Natron-1.0.0")
        self.assertEqual(rc, 0, err)
        # the higher major of V is declared first: the max, not the last
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.B 1", "org.test.V 4"])

    def test_cmake_target_and_default_tag(self):
        # the default is the newest Natron-X.Y.Z ancestor, not the RC
        rc, out, err = self.run_tool(self.config())
        self.assertEqual(rc, 0, err)
        self.assertTrue(out.startswith("# release Natron-1.1.0 "))
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.V 4"])

    def test_cmake_plugin_function(self):
        c = self.config(cmake_plugin_function={
            "file": "cmake/Plugins.cmake", "function": "myplugin",
            "skip": "DEBUG_ONLY"}, header=[])
        del c["cmake_target"]
        rc, out, err = self.run_tool(c, "Natron-1.1.0")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.body(out), ["org.test.A 2", "org.test.V 4"])

    def test_cmake_sources(self):
        c = self.config(cmake_sources={"file": "CMakeLists.txt"})
        del c["cmake_target"]
        # every .cpp file named, whatever if() it is under: B too
        rc, out, err = self.run_tool(c, "Natron-1.1.0")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.B 1", "org.test.V 4"])
        c["cmake_sources"]["exclude"] = ["B"]
        rc, out, err = self.run_tool(c, "Natron-1.1.0")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.V 4"])

    def test_some_makefiles_missing(self):
        c = self.config(make={"makefiles": ["Bundle/Makefile", "X/Makefile"]})
        self.assert_fails(c, "Natron-1.0.0", "Makefiles of the configuration"
                                             " are missing: X/Makefile")

    def test_file_not_in_tree(self):
        c = self.config(cmake_target={"file": "X.cmake", "target": "Bundle"})
        self.assert_fails(c, "Natron-1.1.0", "X.cmake is not in the tree")

    def test_no_plugin(self):
        c = self.config(cmake_plugin_function={
            "file": "cmake/Plugins.cmake", "function": "nothing"})
        del c["cmake_target"]
        self.assert_fails(c, "Natron-1.1.0", "no plug-in")

    def test_bad_usage(self):
        rc, _, err = self.run_tool(self.config(), "Natron-1.0.0", "x")
        self.assertEqual(rc, 1)
        self.assertIn("usage", err)
        p = subprocess.run((sys.executable, "-I", TOOL, "--help"),
                           capture_output=True, text=True, check=False)
        self.assertEqual(p.returncode, 0, p.stderr)
        self.assertIn("Makefile interpreter", p.stdout)
        self.assert_fails(self.config(), "Natron-9.9.9", "no tag Natron-9.9.9")

    def test_bad_config(self):
        cases = [
            ({}, "no 'tag_prefix'"),
            ([], "not an object"),
            (self.config(tag_prefx="x"), "unknown key 'tag_prefx'"),
            (self.config(header="# x"), "'header' is not a list"),
            (self.config(header=[1]), "'header' is not a list of strings"),
            (self.config(make={"makefiles": ["M"], "conditons": {}}),
             "unknown key 'conditons'"),
            (self.config(make={"makefiles": ["M"],
                               "conditions": {"x": "false"}}),
             "are not true or false"),
            (self.config(make={"makefiles": []}), "'makefiles' is empty"),
            (self.config(make={}), "no 'makefiles'"),
            (self.config(cmake_target={"file": "CMakeLists.txt"}),
             "no 'target'"),
            (self.config(cmake_plugin_function={"file": "f",
                                                "function": "g"}),
             "both 'cmake_target' and 'cmake_plugin_function'"),
            (self.config(cmake_sources={"file": "f"}),
             "both 'cmake_target' and 'cmake_sources'"),
            (self.config(cmake_sources={"file": "f", "exclude": "tests"}),
             "'exclude' is not a list"),
            ({"tag_prefix": "Natron-"}, "no 'make', 'cmake_target'"),
        ]
        for config, message in cases:
            with self.subTest(message=message):
                self.assert_fails(config, "Natron-1.0.0", message)


class MakefileTest(unittest.TestCase):
    """makefile_sources()."""

    CPP = ["A/A.cpp", "B/B.cpp", "C/C.cpp"]

    def sources(self, text, conditions=None):
        """Returns the sources of the Makefile text."""
        return rv.makefile_sources(FakeRepo({"M": text}), "T", self.CPP, "M",
                                   conditions or {"ifeq($(X),ON)": True})

    def test_conditions(self):
        text = ("PLUGINOBJECTS = A.o sub.o\nifeq ($(X),ON)\n"
                "PLUGINOBJECTS += B.o\nelse\nPLUGINOBJECTS += C.o\nendif\n")
        self.assertEqual(self.sources(text), ["A/A.cpp", "B/B.cpp"])
        self.assertEqual(self.sources(text, {"ifeq($(X),ON)": False}),
                         ["A/A.cpp", "C/C.cpp"])

    def test_variable(self):
        # the value of the variable when PLUGINOBJECTS is used, after the
        # whole Makefile; "$(X)" and "${X}"; .o words only
        self.assertEqual(self.sources(
            "PLUGINOBJECTS = A.o $(OBJS) ${MORE}\n"
            "OBJS = B.o sub.o\nMORE := C.o lib.a\n"),
            ["A/A.cpp", "B/B.cpp", "C/C.cpp"])

    def test_assignment_replaces(self):
        self.assertEqual(self.sources("PLUGINOBJECTS = A.o\n"
                                      "PLUGINOBJECTS = B.o\n"), ["B/B.cpp"])

    def test_unsupported(self):
        cond = "ifeq ($(X),ON)\n"
        for text, message in [
                (cond + "PLUGINOBJECTS = A.o\nelse ifeq ($(Y),ON)\nendif\n",
                 "M:3: 'else ifeq ($(Y),ON)' is not supported"),
                ("PLUGINOBJECTS := A.o\n", "M:1: a PLUGINOBJECTS assignment"),
                ("PLUGINOBJECTS ?= A.o\n", "a PLUGINOBJECTS assignment"),
                ("override PLUGINOBJECTS = A.o\n",
                 "a PLUGINOBJECTS assignment"),
                ("PLUGINOBJECTS = A.o \\\n  $(MORE)\n",
                 "M:1: the variable $(MORE) in PLUGINOBJECTS is not"),
                ("PLUGINOBJECTS = $(O)\nO = A.o\nO += B.o\n",
                 "M:1: the variable $(O) in PLUGINOBJECTS is not"),
                ("PLUGINOBJECTS = $(O)\nO ?= A.o\n", "the variable $(O)"),
                ("PLUGINOBJECTS = $(O)\nO = $(P)\nP = A.o\n",
                 "the variable $(O)"),
                ("PLUGINOBJECTS = $(O)\n" + cond + "O = A.o\nendif\n",
                 "the variable $(O)"),
                ("PLUGINOBJECTS = $(O).o $(subst x,y,A.o)\nO = A\n",
                 "the variable $(O).o"),
                (cond + "PLUGINOBJECTS = A.o\n", "without endif"),
                ("endif\n", "M:1: endif without a conditional"),
                ("ifeq ($(Y),ON)\nPLUGINOBJECTS = A.o\nendif\n",
                 "M:2: PLUGINOBJECTS under a condition that is not in"),
        ]:
            with self.subTest(message=message):
                with self.assertRaises(SystemExit) as e:
                    self.sources(text)
                self.assertIn(message, str(e.exception))

    def test_ambiguous_object(self):
        with self.assertRaises(SystemExit) as e:
            rv.makefile_sources(FakeRepo({"M": "PLUGINOBJECTS = A.o\n"}), "T",
                                ["A/A.cpp", "B/A.cpp"], "M", {})
        self.assertIn("A.o matches A/A.cpp B/A.cpp", str(e.exception))


class CMakeTargetTest(unittest.TestCase):
    """cmake_target_sources()."""

    TREE = ["A/A.cpp", "B/B.cpp", "C/C.cpp", "D/D.cpp", "sub"]

    def sources(self, text, conditions=None):
        """Returns the sources of target T of the CMake text."""
        conf = {"file": "C", "target": "T",
                "conditions": conditions or {"X": True, "Y": False}}
        return rv.cmake_target_sources(FakeRepo({"C": text}), "tag",
                                       self.TREE, conf)

    def test_elseif_else(self):
        text = ("set(SOURCES A/A.cpp)\n"
                "if(Y)\n list(APPEND SOURCES B/B.cpp)\n"
                "elseif(X)\n list(APPEND SOURCES C/C.cpp)\n"
                "else()\n list(APPEND SOURCES D/D.cpp)\nendif()\n"
                "add_ofx_plugin(T ${SOURCES})\n")
        self.assertEqual(self.sources(text), ["A/A.cpp", "C/C.cpp"])
        self.assertEqual(self.sources(text, {"X": False, "Y": False}),
                         ["A/A.cpp", "D/D.cpp"])

    def test_object_libraries_and_comments(self):
        text = ("#[[ set(SOURCES B/B.cpp)\n]]\n"
                "set(SOURCES A/A.cpp sub/s.cpp) # sub is a submodule\n"
                "file(WRITE f [=[\nset(SOURCES B/B.cpp)\n]=])\n"
                "add_library(objs OBJECT C/C.cpp)\n"
                "add_library(unused OBJECT D/D.cpp)\n"
                "if(NOT (X AND (Y OR Z)))\n  message(x)\nendif()\n"
                "macro(m)\n  foreach(f ${L})\n  endforeach()\nendmacro()\n"
                "add_ofx_plugin (T ${SOURCES})\n"
                "target_link_libraries(T PRIVATE objs)\n")
        self.assertEqual(self.sources(text), ["A/A.cpp", "C/C.cpp"])

    def test_nested_condition(self):
        text = ("set(SOURCES A/A.cpp)\nif(NOT (X AND (Y OR Z)))\n"
                " list(APPEND SOURCES B/B.cpp)\nendif()\n"
                "add_ofx_plugin(T ${SOURCES})\n")
        self.assertEqual(self.sources(text, {"NOT (X AND (Y OR Z))": True}),
                         ["A/A.cpp", "B/B.cpp"])

    def test_set_replaces(self):
        self.assertEqual(self.sources(
            "set(SOURCES A/A.cpp)\nset(SOURCES B/B.cpp)\n"
            "set(SOURCES ${SOURCES} C/C.cpp)\nadd_ofx_plugin(T ${SOURCES})\n"),
            ["B/B.cpp", "C/C.cpp"])

    def test_unsupported(self):
        plugin = "add_ofx_plugin(T ${SOURCES})\n"
        for text, message in [
                ("set(SOURCES A/A.cpp)\nlist(REMOVE_ITEM SOURCES A/A.cpp)\n"
                 + plugin, "C:2: list(REMOVE_ITEM SOURCES) is not supported"),
                ("set(SOURCES ${OTHER})\n" + plugin,
                 "C:1: '${OTHER}' in SOURCES is not supported"),
                ("function(f)\n set(SOURCES A/A.cpp)\nendfunction()\n"
                 + plugin, "C:2: set() in a function(), macro()"),
                ("if(NOT (A AND B))\n set(SOURCES A/A.cpp)\nendif()\n"
                 + plugin, "C:2: set() under a condition that is not in"),
                ("set(SOURCES A/A.cpp\n", "C:1: unbalanced parentheses"),
                ("file(WRITE f [=[\nset(SOURCES B/B.cpp)\n",
                 "C:1: an unterminated bracket argument"),
                ("if(X)\n" + plugin, "if() without its end"),
                ("endif()\n", "C:1: endif() without if()"),
                ("set(SOURCES A/A.cpp)\n", "no add_ofx_plugin(T ${SOURCES})"),
                ("add_ofx_plugin(T ${SOURCES} B/B.cpp)\n",
                 "the sources of T are not only"),
                (plugin + "target_sources(T PRIVATE B/B.cpp)\n",
                 "the sources of T are not only"),
                ("set(SOURCES X/X.cpp)\n" + plugin, "X/X.cpp is not in"),
                ("add_library(o OBJECT ${S})\n" + plugin
                 + "target_link_libraries(T o)\n",
                 "C:1: a variable in the sources of o"),
                ("set(SOURCES A/A.cpp) junk\n", "C:1: not a command"),
                ("set(SOURCES A/A.cpp)\nunset(SOURCES)\n" + plugin,
                 "C:2: unset() names SOURCES"),
                ("file(GLOB SOURCES */*.cpp)\n" + plugin,
                 "C:1: file() names SOURCES"),
                ('set("SOURCES" A/A.cpp)\n' + plugin,
                 'C:1: set() with a quoted "SOURCES"'),
                ("set(SOURCES A/A.cpp)\n" + plugin
                 + "list(APPEND SOURCES B/B.cpp)\n",
                 "C:3: SOURCES changed after add_ofx_plugin(T)"),
                ("set(SOURCES A/A.cpp)\nreturn()\n"
                 "list(APPEND SOURCES B/B.cpp)\n" + plugin,
                 "C:3: list() after the return() at tag:C:2"),
                ("add_library(o OBJECT C/C.cpp)\n"
                 "target_sources(o PRIVATE D/D.cpp)\n"
                 "set(SOURCES A/A.cpp)\n" + plugin
                 + "target_link_libraries(T o)\n",
                 "C:2: target_sources() on o, which T links"),
        ]:
            with self.subTest(message=message):
                with self.assertRaises(SystemExit) as e:
                    self.sources(text)
                self.assertIn(message, str(e.exception))


class CMakeSourcesTest(unittest.TestCase):
    """cmake_named_sources()."""

    TREE = ["A/A.cpp", "B/B.cpp", "C/C.cpp", "D/D.cpp", "E/E.cpp", "sub",
            "tests/T.cpp", "top/A/A.cpp"]

    def sources(self, text, path="C", exclude=None):
        """Returns the .cpp files that the CMake text names."""
        conf = {"file": path, "exclude": exclude or ["tests/"]}
        return rv.cmake_named_sources(FakeRepo({path: text}), "tag",
                                      self.TREE, conf)

    def test_named(self):
        text = ("if(X)\n  set(_src_a A/A.cpp)\nelse()\n"
                "  set(_src_a \"B/B.cpp\")\nendif()\n"
                "target_sources(T PRIVATE ${_src_a} C/C.cpp"
                " ${CMAKE_CURRENT_SOURCE_DIR}/D/D.cpp\n"
                "  ${OTHER}/E/E.cpp sub/s.cpp tests/T.cpp)\n"
                "# E/E.cpp\nmessage(STATUS \"E/E.cpp X/X.cpp\")\n"
                "file(WRITE x.cpp.new \"\")\n")
        self.assertEqual(self.sources(text), ["A/A.cpp", "B/B.cpp", "C/C.cpp",
                                              "D/D.cpp"])

    def test_relative_to_the_file(self):
        self.assertEqual(self.sources("set(S A/A.cpp)\n", path="top/C"),
                         ["top/A/A.cpp"])

    def test_not_in_tree(self):
        with self.assertRaises(SystemExit) as e:
            self.sources("set(S A/A.cpp)\nset(S X/X.cpp)\n")
        self.assertIn("tag:C:2: X/X.cpp is not in the tree", str(e.exception))


class CMakeFunctionTest(unittest.TestCase):
    """cmake_function_sources()."""

    CPP = ["A/A.cpp", "A/sub/S.cpp", "B/B.cpp", "C/C.cpp", "D/D.cpp",
           "E/E.cpp", "F.cpp"]

    def sources(self, text):
        """Returns the sources of the plug() table of the CMake text."""
        conf = {"file": "P", "function": "plug", "skip": "DEBUG_ONLY",
                "dirs": ["E/"]}
        return rv.cmake_function_sources(FakeRepo({"P": text}), "tag",
                                         self.CPP, conf)

    def test_dirs(self):
        text = ("function(plug NAME)\n  if(x)\n  endif()\nendfunction()\n"
                "plug(A)\nplug(Bee DIR B)\nplug(C DEBUG_ONLY)\n"
                "plug (D SOURCES F.cpp)\n")
        self.assertEqual(self.sources(text), ["A/A.cpp", "B/B.cpp", "D/D.cpp",
                                              "E/E.cpp", "F.cpp"])

    def test_unsupported(self):
        for text, message in [
                ("if(X)\n plug(A)\nendif()\n", "P:2: plug() under if()"),
                ("macro(m)\n plug(A)\nendmacro()\n", "P:2: plug() under if()"),
                ("plug()\n", "P:1: plug() without a directory"),
                ("plug(A DIR)\n", "P:1: plug() without a directory"),
                ("plug(${D})\n", "P:1: a variable in plug()"),
                ('plug(A SOURCES "F.cpp")\n', "P:1: a quoted word in plug()"),
                ('plug("A")\n', "P:1: a quoted word in plug()"),
        ]:
            with self.subTest(message=message):
                with self.assertRaises(SystemExit) as e:
                    self.sources(text)
                self.assertIn(message, str(e.exception))


class HelpersTest(unittest.TestCase):
    """The C++ helpers."""

    def test_strip_comments_keeps_literals(self):
        self.assertEqual(rv.strip_comments('a // b\n"//c" /* d\n */ 1\'000'),
                         'a \n"//c" \n 1\'000')

    def test_split_args(self):
        self.assertEqual(rv.split_args('"a,b", f(1, 2), 3'),
                         ['"a,b"', " f(1, 2)", " 3"])

    def test_debug_only(self):
        self.assertTrue(rv.debug_only("#ifdef DEBUG\nx", 14))
        self.assertFalse(rv.debug_only("#ifdef DEBUG\n#else\nx", 20))
        self.assertFalse(rv.debug_only("#ifndef DEBUG\nx", 15))
        self.assertFalse(rv.debug_only("#if FOO\nx", 8))

    def test_debug_only_raises(self):
        for text in ("#if 0\nx", "#ifndef DEBUG\n#else\nx",
                     "#if DEBUG > 1\nx"):
            with self.assertRaises(ValueError, msg=text):
                rv.debug_only(text, len(text))

    def test_two_definitions(self):
        repo = FakeRepo({"a.cpp": '#include "a.h"\n#define K 1\n',
                         "a.h": "#define K 2\n"})
        src = rv.Source(repo, "T", "a.cpp", ["a.cpp", "a.h"])
        with self.assertRaisesRegex(ValueError, "several definitions of K"):
            src.value("K")

    def test_no_declaration(self):
        repo = FakeRepo({"a.cpp": "mRegisterPluginFactoryInstance(p)\n"})
        with self.assertRaises(SystemExit) as e:
            rv.scan(repo, "T", ["a.cpp"], ["a.cpp"])
        self.assertIn("no declaration of p", str(e.exception))


if __name__ == "__main__":
    unittest.main()
