"""Exercise the actual shell waiting function without ROS, CAN or motion."""
import json
import os
from pathlib import Path
import re
import subprocess

import pytest


ENTRY = Path(os.environ.get('BRAIN_ROBOT_STARTUP_SCRIPT_UNDER_TEST',
                           '/home/johnwick/start_brain_robot_cube_real.sh'))
BEFORE = Path('/home/johnwick/brain_robot_logs/startup_wait_fix_20261024.8W8Dj3'
              '/before/start_brain_robot_cube_real.sh')
PENDING = dict(success=False, motion_commands=0,
               missing=dict(nodes=[], services=['/apply_planning_scene']))


def function(source, name):
    start = source.index(name + '() {')
    return source[start:source.index('\n}\n', start) + 3]


def run_wait(tmp_path, reports, codes, health_failure=0, cancel=False):
    (tmp_path / 'check_startup_graph.py').touch()
    for i, report in enumerate(reports, 1):
        (tmp_path / f'report{i}').write_text(
            report if isinstance(report, str) else json.dumps(report))
    setup = r'''
set -euo pipefail
PIDS=() WAIT_SECONDS=45 STARTUP_SESSION_ACTIVE="$SHARED"
STARTUP_SESSION_PID=123 STARTUP_SESSION_STATE=/fake/state
SECONDS=0 health_checks=0
fail() { echo "$*" >&2; exit 1; }
center_process_healthy() {
  health_checks=$((health_checks + 1))
  (( HEALTH_FAILURE == 0 || health_checks < HEALTH_FAILURE ))
}
start_group() {
  local tag="$1" count=0
  [[ ! -f "$LOG_DIR/count" ]] || count=$(<"$LOG_DIR/count")
  count=$((count + 1))
  printf '%s' "$count" > "$LOG_DIR/count"
  printf '%s\n' "$*" >> "$LOG_DIR/commands"
  # Three expired windows exceed BOTH the original 45 seconds and two retries.
  SECONDS=$((SECONDS + WAIT_SECONDS))
  cp "$LOG_DIR/report$count" "$LOG_DIR/$tag.log"
  local code
  code=$(sed -n "${count}p" "$LOG_DIR/codes")
  (exit "$code") &
  PIDS+=("$!")
}
'''
    (tmp_path / 'codes').write_text('\n'.join(map(str, codes)) + '\n')
    body = setup + function(ENTRY.read_text(), 'wait_for_startup_graph')
    if cancel:
        body += r'''
trap 'exit 130' INT
start_group() {
  local tag="$1"
  : > "$LOG_DIR/$tag.log"
  (exit 2) &
  PIDS+=("$!")
  kill -INT "$BASHPID"
}
'''
    return subprocess.run(['bash', '-c', body +
        '\nwait_for_startup_graph visual_ready --service /apply_planning_scene'],
        env={**os.environ, 'LOG_DIR': str(tmp_path), 'SCRIPT_DIR': str(tmp_path),
             'SHARED': os.environ.get('TEST_SHARED', '1'),
             'HEALTH_FAILURE': str(health_failure)},
        capture_output=True, text=True, timeout=5)


@pytest.mark.parametrize('shared', ['0', '1'])
def test_waits_beyond_three_windows_then_continues_same_stack(tmp_path, monkeypatch, shared):
    monkeypatch.setenv('TEST_SHARED', shared)
    passed = dict(success=True, motion_commands=0, missing=dict(nodes=[], services=[]))
    result = run_wait(tmp_path, [PENDING] * 3 + [passed], [2, 2, 2, 0])
    assert result.returncode == 0, result.stderr
    assert result.stdout.count('[等待]') == 3
    assert (tmp_path / 'count').read_text() == '4'
    commands = (tmp_path / 'commands').read_text()
    assert commands.count('--timeout 45') == 4
    assert ('check_startup_session.py query' in commands) == (shared == '1')
    for forbidden in ('enable_srv', 'enable_motion', '/arm', 'ip link',
                      'start_brain_robot_cube_real', 'ros2 launch'):
        assert forbidden not in commands


@pytest.mark.parametrize('code', [1, 3, 124, 137])
def test_failed_or_timed_out_checker_is_not_a_not_ready_report(tmp_path, code):
    result = run_wait(tmp_path, [PENDING], [code])
    assert result.returncode == 1
    assert (tmp_path / 'count').read_text() == '1'
    assert '[等待]' not in result.stdout


@pytest.mark.parametrize('report', [
    'not JSON', {}, dict(PENDING, success=True), dict(PENDING, motion_commands=1),
    dict(PENDING, motion_commands=False),
    dict(PENDING, missing=dict(nodes=[], services=[])),
    dict(PENDING, missing=dict(nodes=[], services=['/x'], session=['stale'])),
    dict(PENDING, missing=dict(nodes=[], services=['relative'])),
    dict(PENDING, missing=dict(nodes=[], services='/not-a-list')),
])
def test_only_valid_graph_not_ready_report_can_retry(tmp_path, report):
    result = run_wait(tmp_path, [report], [2])
    assert result.returncode == 1
    assert (tmp_path / 'count').read_text() == '1'


def test_control_process_death_still_interrupts_wait(tmp_path):
    result = run_wait(tmp_path, [PENDING], [2], health_failure=2)
    assert result.returncode == 1
    assert '必要控制或感知节点退出' in result.stderr


def test_cancel_is_not_swallowed(tmp_path):
    assert run_wait(tmp_path, [PENDING], [2], cancel=True).returncode == 130


def test_only_graph_wait_function_changes():
    from test_debug_ready_dependency import normalize_display_dependency
    from test_visual_start_reply import normalize_visual_start_patch
    before = BEFORE.read_text()
    # The later auxiliary-display fix has its own full-entry exact scope test.
    after = normalize_display_dependency(normalize_visual_start_patch(ENTRY.read_text()))
    assert before.replace(function(before, 'wait_for_startup_graph'), '') == \
        after.replace(function(after, 'wait_for_startup_graph'), '')
    for name in re.findall(r'^([a-zA-Z_][a-zA-Z0-9_]*)\(\) \{', before, re.M):
        if name != 'wait_for_startup_graph':
            assert function(before, name) == function(after, name)
