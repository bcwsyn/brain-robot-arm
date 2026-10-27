"""Exercise the real shell wait; no ROS, CAN, commands or robot connections."""
from pathlib import Path
import os
import subprocess

import pytest

ENTRY = Path('/home/johnwick/start_brain_robot_cube_real.sh')
BEFORE = Path('/home/johnwick/brain_robot_logs/reset_completion_wait_20261024.l4QKS4'
              '/before/start_brain_robot_cube_real.sh')


def function(text, name):
    start = text.index(name + '() {')
    return text[start:text.index('\n}\n', start) + 3]


def normalize_reset_wait_patch(text):
    return text.replace(function(text, 'wait_for_zero_reset'),
                        function(BEFORE.read_text(), 'wait_for_zero_reset'), 1)


def test_only_outer_reset_completion_wait_changed():
    assert normalize_reset_wait_patch(ENTRY.read_text()) == BEFORE.read_text()
    actual = function(ENTRY.read_text(), 'wait_for_zero_reset')
    assert 'deadline=' not in actual and 'SECONDS' not in actual
    assert actual.count('timeout -k 2s 3s ros2 topic echo --once') == 3
    for forbidden in ('service call', 'topic pub', 'enable_srv', 'ip link', 'trajectory'):
        # Only a comment mentions nominal trajectory duration.
        assert forbidden not in '\n'.join(line for line in actual.splitlines()
                                          if not line.strip().startswith('#'))
    controller = ENTRY.parent / 'piper_ws/src/brain_robot_pick_place/src/visual_search_controller.cpp'
    source = controller.read_text()
    assert 'std::chrono::duration<double>(prepare_execution_timeout_s_)' in source
    assert 'CurrentJointLocked(joint_names_[index])' in source
    assert 'joint_position_tolerance_' in source


def run_wait(tmp_path, reasons, states=(), *, unhealthy=0, veto=False,
             veto_on_complete=False, cancel=False):
    for kind, values in [('reason', reasons), ('state', states)]:
        (tmp_path / (kind + '_replies')).write_text('\n'.join(values) + '\n')
    if veto:
        (tmp_path / 'external_stop.json').touch()
    setup = r'''
set -euo pipefail
unset SECONDS
SECONDS=0 checks=0 PARENT=$BASHPID
trap 'exit 130' INT
center_process_healthy() {
  checks=$((checks + 1))
  (( UNHEALTHY == 0 || checks < UNHEALTHY ))
}
timeout() { shift 2; shift; "$@"; }
ros2() {
  printf '%s\n' "$*" >> "$LOG_DIR/queries"
  local kind=state count=0 value
  [[ "${@: -1}" != /brain_robot_visual_control/reason ]] || kind=reason
  [[ ! -f "$LOG_DIR/${kind}_count" ]] || count=$(<"$LOG_DIR/${kind}_count")
  count=$((count + 1))
  printf '%s' "$count" > "$LOG_DIR/${kind}_count"
  value=$(sed -n "${count}p" "$LOG_DIR/${kind}_replies")
  [[ -n "$value" ]] || value=__MISS__
  if [[ "$value" == RESET_COMPLETE && "$VETO_ON_COMPLETE" == 1 ]]; then
    touch "$LOG_DIR/external_stop.json"
  fi
  if [[ "$CANCEL" == 1 ]]; then kill -INT "$PARENT"; fi
  [[ "$value" != __MISS__ ]] || return 124
  printf 'data: %s\n---\n' "$value"
}
sleep() {
  # Advance wall time without ever touching the real robot or waiting.
  SECONDS=$((SECONDS + 60))
  printf '%s\n' "$SECONDS" >> "$LOG_DIR/virtual_wall_seconds"
  (( SECONDS < 2000 )) || exit 91
}
'''
    return subprocess.run(['bash', '-c', setup +
        function(ENTRY.read_text(), 'wait_for_zero_reset') + '\nwait_for_zero_reset'],
        env={**os.environ, 'LOG_DIR': str(tmp_path), 'UNHEALTHY': str(unhealthy),
             'VETO_ON_COMPLETE': str(int(veto_on_complete)), 'CANCEL': str(int(cancel))},
        capture_output=True, text=True, timeout=4)


def test_progressing_controller_can_finish_after_old_outer_deadline(tmp_path):
    result = run_wait(tmp_path, ['RESET_AUTHORIZED'] * 4 + ['RESET_COMPLETE'],
                      ['PREPARE'] * 4)
    assert result.returncode == 0, result.stderr
    assert (tmp_path / 'virtual_wall_seconds').read_text().splitlines() == ['60','120','180','240']
    assert '六轴已到达软件零点' in result.stdout
    assert (tmp_path / 'reason_count').read_text() == '5'


def test_controller_execution_failure_remains_authoritative(tmp_path):
    result = run_wait(tmp_path, ['RESET_AUTHORIZED'] * 5 + ['PREPARE_EXECUTION_FAILED'],
                      ['PREPARE'] * 5 + ['FAULT'])
    assert result.returncode == 1
    assert '控制器报告回位故障' in result.stderr
    assert '六轴已到达' not in result.stdout
    assert (tmp_path / 'virtual_wall_seconds').read_text().splitlines()[-1] == '300'


@pytest.mark.parametrize('reason,state', [('PREPARE_CANCELLED','FAULT'),
    ('PIPER_ADAPTER_DISARMED','FAULT'), ('EOG_OR_EXTERNAL_EMERGENCY_STOP','FAULT'),
    ('USER_STOP','STOPPED'), ('WAITING_FOR_START','IDLE'), ('NOT_RESET_COMPLETE','STOPPED')])
def test_explicit_fault_or_stop_never_becomes_success_or_retry(tmp_path,reason,state):
    result = run_wait(tmp_path, [reason,reason], [state])
    assert result.returncode == 1
    assert '六轴已到达' not in result.stdout
    assert not (tmp_path / 'virtual_wall_seconds').exists()


def test_terminal_state_race_rechecks_completion_reason(tmp_path):
    result = run_wait(tmp_path, ['RESET_AUTHORIZED','RESET_COMPLETE'], ['STOPPED'])
    assert result.returncode == 0
    assert (tmp_path / 'reason_count').read_text() == '2'


def test_missing_cli_sample_not_controller_failure_or_completion(tmp_path):
    result = run_wait(tmp_path, ['__MISS__','__MISS__','RESET_COMPLETE'],
                      ['__MISS__','PREPARE'])
    assert result.returncode == 0
    assert (tmp_path / 'virtual_wall_seconds').read_text().splitlines() == ['60','120']


def test_missing_reason_after_terminal_state_waits_for_actual_reason(tmp_path):
    result = run_wait(tmp_path, ['RESET_AUTHORIZED','__MISS__','RESET_COMPLETE'], ['STOPPED'])
    assert result.returncode == 0
    assert (tmp_path / 'virtual_wall_seconds').read_text().strip() == '60'


@pytest.mark.parametrize('settings', [dict(unhealthy=1), dict(unhealthy=2),
    dict(veto=True), dict(veto_on_complete=True)])
def test_health_and_external_veto_win_even_when_completion_arrives(tmp_path, settings):
    result = run_wait(tmp_path, ['RESET_COMPLETE'], **settings)
    assert result.returncode == 1
    assert '六轴已到达' not in result.stdout


def test_user_cancel_not_swallowed_by_topic_query(tmp_path):
    assert run_wait(tmp_path, ['RESET_AUTHORIZED'], ['PREPARE'], cancel=True).returncode == 130
