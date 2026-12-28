"""Exercise oneshot with a live input stream, rather than simulation EOF."""
import json
import os
from pathlib import Path
import select
import subprocess
import sys
import tempfile

frames = [line.split('|')[1] for line in
          Path('simulations/simulation_multiple_qcalorics.txt').read_text().splitlines()
          if line.startswith('telegram=')]
ids = ['78563412', '78563413', '88563414']

# The same green OK and red ERROR as printOK and printERROR in tests/include.sh.
GREEN = '\033[37;1;42m'
RED = '\033[1;37;41m'
NC = '\033[0m'
failed = False


def print_ok(msg):
    print(GREEN + ' OK ' + NC + ' ' + msg, flush=True)


def print_error(msg):
    global failed
    failed = True
    print(RED + ' ERROR ' + NC + ' [' + os.path.basename(__file__) + '] ' + msg, flush=True)


def check(label, meters, sequence, useconfig=False, oneshot=True):
    try:
        run(label, meters, sequence, useconfig, oneshot)
    except Exception as e:
        msg = str(e) or type(e).__name__
        print_error(msg if msg.startswith(label) else label + ': ' + msg)
    else:
        print_ok(label)


def run(label, meters, sequence, useconfig, oneshot):
    with tempfile.TemporaryDirectory() as directory, tempfile.TemporaryFile() as errors:
        options = ['--oneshot'] if oneshot else []
        if useconfig:
            root = Path(directory)
            (root / 'etc/wmbusmeters.d').mkdir(parents=True)
            (root / 'etc/wmbusmeters.conf').write_text(
                'device=stdin:hex\nformat=json\n')
            for i, expression in enumerate(meters):
                (root / f'etc/wmbusmeters.d/meter{i}').write_text(
                    f'name=Meter{i}\ndriver=qcaloric\nid={expression}\nkey=\n')
            options += [f'--useconfig={directory}']
        else:
            options += ['--format=json', 'stdin:hex']
            for i, expression in enumerate(meters):
                options += [f'Meter{i}', 'qcaloric', expression, '']
        with subprocess.Popen([sys.argv[1]] + options, stdin=subprocess.PIPE,
                              stdout=subprocess.PIPE, stderr=errors) as process:
            try:
                for index, frame in enumerate(sequence):
                    process.stdin.write((frames[frame] + '\n').encode())
                    process.stdin.flush()
                    assert select.select([process.stdout], [], [], 5)[0], label + ': no reading'
                    line = process.stdout.readline()
                    assert line, label + ': stopped before the next meter'
                    assert json.loads(line)['id'] == ids[frame], label
                    if index < len(sequence) - 1 or not oneshot:
                        # An update must not stop collection while another ID is outstanding.
                        try:
                            process.wait(timeout=0.2)
                        except subprocess.TimeoutExpired:
                            pass
                        else:
                            raise AssertionError(label + ': stopped too early')
                if oneshot:
                    assert process.wait(timeout=5) == 0, label
                else:
                    process.terminate()
                    process.wait(timeout=5)
            finally:
                if process.poll() is None:
                    process.kill()
                    process.wait()


check('comma-separated IDs', ['78563412,78563413'], [0, 1], useconfig=True)
check('reversed reception order', ['78563412,78563413'], [1, 0])
check('duplicate listed IDs', ['78563412,78563412,78563413'], [0, 1])
check('wildcard cannot satisfy another template', ['78*', '88563414'], [0, 1, 2])
check('single wildcard', ['*'], [0])
check('excluded ID is not required', ['78563412,!88563414'], [0])
check('qualified addresses', ['78563412.M=QDS,78563413.M=QDS'], [0, 1])
check('continuous collection remains active', ['78563412,78563413'], [0, 1], oneshot=False)

sys.exit(1 if failed else 0)
