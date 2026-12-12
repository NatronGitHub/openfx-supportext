# ***** BEGIN LICENSE BLOCK *****
# This file is part of openfx-supportext <https://github.com/NatronGitHub/openfx-supportext>,
# (C) 2018-2027 The Natron developers
#
# openfx-supportext is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# openfx-supportext is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with openfx-supportext.  If not, see <http://www.gnu.org/licenses/gpl-2.0.html>
# ***** END LICENSE BLOCK *****
"""Runs a Python script in the reference host through $REFHOST_RUN.

$REFHOST_RUN names a program called as `$REFHOST_RUN SCRIPT.py LOG`: it runs
SCRIPT.py headless in the reference host's Python, writes its output to LOG,
stops it after $REFHOST_TIMEOUT seconds and exits with the host's status. The
parity tools that render in the reference host (refhost_diff.py,
noise_quantiles.py) run their scripts through run().
"""

import os
import subprocess


class RefhostError(RuntimeError):
    """A reference-host run, or a step of the parity tools, failed."""


# the time the wrapper may take beyond the reference host's own timeout
GRACE = 60


def run(script, log, timeout, env=None, stdout=None):
    """Runs script in the reference host and returns its exit status.

    Args:
        script: the Python script to run.
        log: the file that gets the reference host's output.
        timeout: the seconds the reference host may run ($REFHOST_TIMEOUT);
            the wrapper gets SIGTERM GRACE seconds later, and the status is
            then 124.
        env: the environment (default: this process's).
        stdout: where the wrapper's own output goes (default: inherited).

    Raises:
        RefhostError: $REFHOST_RUN is not set, or the wrapper ignored SIGTERM
            for GRACE seconds after the timeout (it is left running).
    """
    runner = os.environ.get('REFHOST_RUN')
    if not runner:
        raise RefhostError(
            'set REFHOST_RUN to the program that runs a Python script in the'
            ' reference host (see refhost.py)'
        )
    env = dict(os.environ if env is None else env)
    env['REFHOST_TIMEOUT'] = str(timeout)
    cmd = [runner, script, log]
    # Not a with block: Popen.__exit__ would wait for a wrapper that ignores
    # SIGTERM, and such a wrapper is reported, never killed.
    proc = subprocess.Popen(cmd, env=env, stdout=stdout)
    try:
        return proc.wait(timeout=timeout + GRACE)
    except subprocess.TimeoutExpired:
        # SIGTERM, so that the wrapper can stop the reference host
        proc.terminate()
        try:
            proc.wait(timeout=GRACE)
        except subprocess.TimeoutExpired:
            raise RefhostError(
                '%s (pid %d) ignored SIGTERM for %d s; stop it by hand'
                % (runner, proc.pid, GRACE)
            ) from None
        return 124
