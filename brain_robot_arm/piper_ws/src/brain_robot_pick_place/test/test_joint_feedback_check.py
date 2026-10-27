import importlib.util
from pathlib import Path
import pytest
import subprocess

path = Path(__file__).resolve().parents[1] / 'scripts/check_joint_feedback.py'
spec = importlib.util.spec_from_file_location('joint_feedback_check', path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
NAMES = ['joint' + str(i) for i in range(1, 7)]

def sample(w, t, names=NAMES, positions=None, age=0, stamp=None):
    now = int((100 + t) * 1e9)
    return w.observe(names, [0.] * len(names) if positions is None else positions,
                     now - int(age * 1e9) if stamp is None else stamp, now, t)

def test_complete_continuity_passes_only_after_two_seconds():
    w = module.FeedbackWindow()
    assert not sample(w, 0)
    assert not sample(w, 1)
    assert sample(w, 2)

@pytest.mark.parametrize('names,positions', [
    (['joint1', 'joint6'], [0., 0.]), (NAMES[:-1], [0.] * 5),
    (NAMES, [0.] * 5), (NAMES + ['joint1'], [0.] * 7),
    (NAMES, [float('nan')] + [0.] * 5),
    (NAMES, [float('inf')] + [0.] * 5)])
def test_incomplete_duplicate_nonfinite_rejected(names, positions):
    w = module.FeedbackWindow()
    assert not sample(w, 0, names, positions)
    assert w.rejected == 1

@pytest.mark.parametrize('age', [1.1, -0.3])
def test_invalid_age_rejected(age):
    w = module.FeedbackWindow()
    assert not sample(w, 0, age=age)
    assert w.reason == 'STALE_OR_FUTURE_STAMP'

def test_duplicate_or_backwards_stamp_rejected():
    w = module.FeedbackWindow()
    sample(w, 0)
    assert not sample(w, .1, stamp=100000000000)
    assert not sample(w, .2, stamp=99999999999)
    assert w.count == 0

def test_gap_restarts_continuity():
    w = module.FeedbackWindow()
    sample(w, 0)
    assert not sample(w, 2)
    assert not sample(w, 3)
    assert sample(w, 4)

def test_fast_burst_cannot_replace_continuity():
    w = module.FeedbackWindow()
    for t in range(100):
        assert not sample(w, t / 1000)

def test_bad_sample_resets_window():
    w = module.FeedbackWindow()
    sample(w, 0); sample(w, 1)
    assert not sample(w, 2, age=2)
    assert not sample(w, 3)
    assert not sample(w, 4)
    assert sample(w, 5)

def test_measured_finger_axes_are_supported():
    w = module.FeedbackWindow()
    for t in [0, 1]:
        assert not sample(w, t, NAMES + ['joint7', 'joint8'])
    assert sample(w, 2, NAMES + ['joint7', 'joint8'])


@pytest.mark.parametrize('helper_exit,expected', [(0, 0), (2, 1)])
def test_actual_entry_function_honors_helper_result(tmp_path, helper_exit, expected):
    entry = (Path.home() / 'start_brain_robot_cube_real.sh').read_text()
    body = entry.split('wait_for_joint_feedback() {', 1)[1].split('\n}', 1)[0]
    (tmp_path / 'check_joint_feedback.py').write_text(
        'import sys\nassert sys.argv[1:] == ["--topic", "/offline_joint_test", "--timeout", "1"]\n'
        + 'raise SystemExit(' + str(helper_exit) + ')\n')
    command = ('SCRIPT_DIR="$1"; WAIT_SECONDS=1; fail() { echo "$*"; exit 1; }; '
               + 'wait_for_joint_feedback() {' + body + '\n}\n'
               + 'wait_for_joint_feedback /offline_joint_test')
    result = subprocess.run(['bash', '-c', command, 'test', str(tmp_path)],
                            capture_output=True, text=True, timeout=8)
    assert result.returncode == expected, result.stdout + result.stderr


def test_missing_helper_fails_closed(tmp_path):
    entry = (Path.home() / 'start_brain_robot_cube_real.sh').read_text()
    body = entry.split('wait_for_joint_feedback() {', 1)[1].split('\n}', 1)[0]
    command = ('SCRIPT_DIR="$1"; WAIT_SECONDS=1; fail() { echo "$*"; exit 1; }; '
               + 'wait_for_joint_feedback() {' + body + '\n}\n'
               + 'wait_for_joint_feedback /offline_joint_test')
    result = subprocess.run(['bash', '-c', command, 'test', str(tmp_path)],
                            capture_output=True, text=True, timeout=8)
    assert result.returncode == 1
    assert '缺少只读反馈核验程序' in result.stdout
