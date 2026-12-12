#!/usr/bin/env python3
"""Tests of released-versions.py, on a small git repository made for them.

Run: python3 -I tools/test_released_versions.py
"""

import importlib.util
import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.dont_write_bytecode = True  # no __pycache__ next to the tool
TOOL = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                    "released-versions.py")
_spec = importlib.util.spec_from_file_location("released_versions", TOOL)
rv = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(rv)

IDS_H = """\
#define kPluginA "org.test.A"
#define kMajorA 2
#define kPrefix "org.test."
"""

A_CPP = """\
#include "../ids.h"
// mRegisterPluginFactoryInstance(commented)
static AFactory p(kPluginA, kMajorA, 0);
mRegisterPluginFactoryInstance(p)
static VFactory<3> v(kPrefix "V", 1);
mRegisterPluginFactoryInstance(v)
static VFactory<4> v4(kPrefix "V", 0);
mRegisterPluginFactoryInstance(v4)
#ifdef DEBUG
static DFactory d("org.test.Debug", 1, 0);
mRegisterPluginFactoryInstance(d)
#endif
"""

B_CPP = """\
static BFactory b("org.test.B", 1, 0);
mRegisterPluginFactoryInstance(b)
"""

MAKEFILE = """\
PLUGINOBJECTS = A.o
ifeq ($(WITH_B),ON)
PLUGINOBJECTS += \\
  B.o
endif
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


class ReleasedVersionsTest(unittest.TestCase):
    """End-to-end runs on a repository with make and CMake releases."""

    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory(prefix="relver-test.")
        cls.top = cls.tmp.name
        cls.git("init", "-q")
        cls.write("ids.h", IDS_H)
        cls.write("A/A.cpp", A_CPP)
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
        subprocess.run(("git", "-C", cls.top, "-c", "user.name=t",
                        "-c", "user.email=t@t", "-c", "commit.gpgsign=false",
                        "-c", "tag.gpgsign=false") + args,
                       check=True, capture_output=True)

    @classmethod
    def write(cls, path, text):
        os.makedirs(os.path.dirname(os.path.join(cls.top, path)),
                    exist_ok=True)
        with open(os.path.join(cls.top, path), "w", encoding="utf-8") as f:
            f.write(text)

    @classmethod
    def commit(cls, tag):
        cls.git("add", "-A")
        cls.git("commit", "-q", "-m", tag)
        cls.git("tag", tag)

    def run_tool(self, config, *args):
        """Runs the tool with config; returns (exit status, stdout, stderr)."""
        path = os.path.join(self.top, "config.json")
        with open(path, "w", encoding="utf-8") as f:
            json.dump(config, f)
        p = subprocess.run((sys.executable, "-I", TOOL, path) + args,
                           capture_output=True, text=True)
        return p.returncode, p.stdout, p.stderr

    def body(self, out):
        """Returns the lines of out after the "# release" line."""
        lines = out.splitlines()
        self.assertRegex(lines[0], r"^# release Natron-\d+\.\d+\.\d+ "
                                   r"\d{4}-\d\d-\d\d$")
        return lines[1:]

    def config(self, **kw):
        c = {"tag_prefix": "Natron-", "header": ["# bundles Bundle"],
             "make": {"makefiles": ["Bundle/Makefile"],
                      "conditions": {"ifeq($(WITH_B),ON)": True}},
             "cmake_target": {"target": "Bundle",
                              "conditions": {"WITH_B": False}}}
        c.update(kw)
        return c

    def test_make_release(self):
        rc, out, err = self.run_tool(self.config(), "Natron-1.0.0")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.B 1", "org.test.V 4"])

    def test_make_condition_off(self):
        c = self.config(make={"makefiles": ["Bundle/Makefile"],
                              "conditions": {"ifeq($(WITH_B),ON)": False}})
        rc, out, err = self.run_tool(c, "Natron-1.0.0")
        self.assertEqual(rc, 0, err)
        self.assertNotIn("org.test.B 1", out)

    def test_make_unknown_condition_fails(self):
        c = self.config(make={"makefiles": ["Bundle/Makefile"]})
        rc, _, err = self.run_tool(c, "Natron-1.0.0")
        self.assertEqual(rc, 1)
        self.assertIn("not in the configuration", err)

    def test_cmake_target_and_default_tag(self):
        # the default is the newest Natron-X.Y.Z ancestor, not the RC
        rc, out, err = self.run_tool(self.config())
        self.assertEqual(rc, 0, err)
        self.assertTrue(out.startswith("# release Natron-1.1.0 "))
        self.assertEqual(self.body(out), ["# bundles Bundle", "org.test.A 2",
                                          "org.test.V 4"])

    def test_cmake_unknown_condition_fails(self):
        c = self.config(cmake_target={"target": "Bundle"})
        rc, _, err = self.run_tool(c, "Natron-1.1.0")
        self.assertEqual(rc, 1)
        self.assertIn("not in the configuration", err)

    def test_cmake_plugin_function(self):
        c = self.config(cmake_plugin_function={
            "file": "cmake/Plugins.cmake", "function": "myplugin",
            "skip": "DEBUG_ONLY"}, header=[])
        del c["cmake_target"]
        rc, out, err = self.run_tool(c, "Natron-1.1.0")
        self.assertEqual(rc, 0, err)
        self.assertEqual(self.body(out), ["org.test.A 2", "org.test.V 4"])

    def test_bad_usage(self):
        rc, _, err = self.run_tool(self.config(), "Natron-1.0.0", "x")
        self.assertEqual(rc, 1)
        self.assertIn("usage", err)
        rc, _, err = self.run_tool({}, "Natron-1.0.0")
        self.assertEqual(rc, 1)
        self.assertIn("tag_prefix", err)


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


if __name__ == "__main__":
    unittest.main()
