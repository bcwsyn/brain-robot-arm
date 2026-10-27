"""Exercise shell startup gates with fake ROS commands, never ROS/CAN output."""
import os
from pathlib import Path
import re
import subprocess

import pytest


SOURCE = Path(__file__).parents[4] / "scripts" / "start_brain_robot_cube_real.sh"
if not SOURCE.exists():
    SOURCE = Path.home() / "start_brain_robot_cube_real.sh"
SOURCE = Path(os.environ.get("BRAIN_ROBOT_STARTUP_SCRIPT_UNDER_TEST", SOURCE))


def function(name):
    source = SOURCE.read_text()
    start = source.index(name + "() {")
    return source[start:source.index("\n}\n", start) + 3]


@pytest.mark.parametrize('return_rc,disable_rc,expected,calls', [
    (1, 0, 1, ['return_home']),
    (0, 1, 1, ['return_home', 'disable_after_home']),
    (0, 0, 0, ['return_home', 'disable_after_home']),
])
def test_completed_pick_place_remains_separate_from_finalize_result(tmp_path, return_rc, disable_rc, expected, calls):
    trace = tmp_path/'trace'
    mock = r'''
PICK_PLACE_COMPLETE=0
record_return_intent() { :; }
return_stage_record() { :; }
timeout() { if [[ "$1" == -k ]]; then shift 2; fi; shift; "$@"; }
center_process_healthy() { return 0; }
ros2() { printf 'data: RELEASE_COMPLETE_HOLDING_SAFE_RETREAT\n'; }
reset_zero_sequence() { echo return_home >> "$TRACE"; return "$RETURN_RC"; }
disable_after_confirmed_reset() { echo disable_after_home >> "$TRACE"; return "$DISABLE_RC"; }
'''
    script=mock+function('wait_for_grasp_release_and_finalize')+r'''
wait_for_grasp_release_and_finalize
rc=$?
printf 'completed=%s rc=%s\n' "$PICK_PLACE_COMPLETE" "$rc"
exit "$rc"
'''
    result=subprocess.run(['bash','-c',script],capture_output=True,timeout=3,
        env={**os.environ,'TRACE':str(trace),'RETURN_RC':str(return_rc),'DISABLE_RC':str(disable_rc)})
    assert result.returncode==expected
    assert trace.read_text().splitlines()==calls
    assert f'completed=1 rc={expected}'.encode() in result.stdout


def test_reset_stop_callers_bound_without_changing_return_permission():
    body=function('reset_zero_sequence')
    assert body.count('timeout -k 2s 5s ros2 service call')==2
    assert body.index('enable_physical_motion || return 1') < body.index('request_zero_reset')
    assert 'retry' not in body
    cleanup=function('cleanup')
    assert '${PICK_PLACE_COMPLETE:-0} && ! SUCCESSFUL_CYCLE_COMPLETE' in cleanup
    assert '方块抓取、放回和撤离已完成；回零/失能收尾尚未完成。' in cleanup


def test_all_disposable_ros_cli_calls_have_hard_shutdown_bounds():
    assert not re.search(r'timeout\s+\d+s\s+ros2\s+', SOURCE.read_text())


def test_enable_cli_is_single_bounded_call_and_arm_requires_typed_reply():
    # Dynamic hung-enable and slow-teardown cases are in test_motion_handshake.
    body=function('enable_physical_motion')
    assert body.count('ros2 service call /enable_srv')==1
    assert 'timeout -k 2s 8s' in body
    assert '|| enable_status=$?' in body and 'enable_cli.log' in body
    assert 'timeout -k 2s 40s' in body
    assert '"$MOTION_HANDSHAKE_HELPER" run' in body
    assert '"$MOTION_HANDSHAKE_HELPER" validate' in body
    assert body.index('stop_motion_handshake_worker\n  if') < body.index('MOTION_ARMED=1')
    assert 'ros2 service call /piper_jog_adapter/arm' not in body
    assert 'success=True' not in body


def test_grasp_state_discovery_is_bounded_and_does_not_mask_controller_fault(tmp_path):
    body = function('wait_for_grasp_release_and_finalize')
    assert body.count('timeout -k 2s 12s ros2 topic echo --once') == 3
    mock = r'''
center_process_healthy() { return 0; }
timeout() { shift 2; shift; "$@"; }
ros2() { printf 'data: FAULT_TERMINAL_DEPTH_STAGE_FAILED\n'; }
reset_zero_sequence() { exit 99; }
disable_after_confirmed_reset() { exit 98; }
'''
    result = subprocess.run(['bash', '-c', mock+body+'\nwait_for_grasp_release_and_finalize'],
                            capture_output=True, timeout=3)
    assert result.returncode == 1
    assert b'FAULT_TERMINAL_DEPTH_STAGE_FAILED' in result.stderr


def test_support_handshake_has_finite_startup_grace_without_skipping_verification():
    body = function('apply_support_scene')
    assert 'timeout -k 2s 25s' not in body and '--timeout 15 --wait-for-services' in body
    assert 'start_group support_scene' in body and 'center_process_healthy' in body
    assert 'external_stop.json' in body and 'wait "$checker"' in body
    assert '--expected-sha256 "$SUPPORT_SCENE_SHA256"' in body
    assert '--report "$LOG_DIR/support_scene.json"' in body
    assert 'fail ' in body and '|| true' not in body


def test_prestart_stop_cli_has_hard_deadline_even_if_caller_ignores_term(tmp_path):
    body = function('restart_visual_sequence')
    assert body.count('timeout -k 2s 5s ros2 service call') == 2
    # Disposable local fake executable; no real ROS command is used. Shorten
    # both deadlines only for this test, retaining the actual timeout utility.
    body = body.replace('timeout -k 2s 5s', 'timeout -k .10s .15s')
    trace = tmp_path / 'trace'
    fake = tmp_path / 'ros2'
    fake.write_text('#!/bin/bash\nprintf "cli %s\\n" "$*" >> "$TRACE"\n'
                    'trap "" TERM\nwhile :; do sleep .02; done\n')
    fake.chmod(0o700)
    mock = ('enable_physical_motion() { printf "enable\\n" >> "$TRACE"; }\n'
            'start_visual_sequence() { printf "start\\n" >> "$TRACE"; }\n')
    result = subprocess.run(['bash', '-c', mock+body+'\nrestart_visual_sequence'],
                            env={**os.environ, 'PATH': str(tmp_path)+os.pathsep+os.environ['PATH'],
                                 'TRACE': str(trace)}, capture_output=True, timeout=3)
    assert result.returncode == 0
    lines = trace.read_text().splitlines()
    assert len([line for line in lines if line.startswith('cli ')]) == 2
    assert lines[-2:] == ['enable', 'start']


@pytest.mark.parametrize("ack,state,reason,expected", [
    ("True", "SEARCH", "OBSERVE_POSE_REACHED", 0),
    ("True", "ALIGN", "TARGET_ACQUIRED", 0),
    ("True", "GRASP_READY", "DEPTH_BASE_LOCK_REACQUIRED", 0),
    ("False", "SEARCH", "OBSERVE_POSE_REACHED", 1),
    ("True", "FAULT", "PREPARE_EXECUTION_FAILED", 1),
    ("True", "FAULT", "PIPER_ADAPTER_DISARMED", 1),
    ("True", "FAULT", "OBSERVE_POSE_REACHED", 1),
    ("True", "STOPPED", "USER_STOP", 1),
    ("True", "IDLE", "WAITING_FOR_START", 1),
])
def test_start_ack_is_separate_from_feedback_completion(tmp_path, ack, state, reason, expected):
    trace = tmp_path / "trace"
    mock = r'''
request_trigger_reply() {
  printf 'typed_request %s\n' "$1" >> "$TRACE"
  [[ "$ACK" == True ]]
}
timeout() {
  printf '%s\n' "$*" >> "$TRACE"
  if [[ "$1" == -k ]]; then shift 2; fi
  shift
  "$@"
}
ros2() {
  if [[ "$1" == service ]]; then
    printf 'success=%s\n' "$ACK"
  elif [[ "${*: -1}" == /brain_robot_visual_control/state ]]; then
    printf 'data: %s\n' "$STATE"
  else
    printf 'data: %s\n' "$REASON"
  fi
}
'''
    result = subprocess.run(["bash", "-c", mock + function("start_visual_sequence") +
                             "\nstart_visual_sequence"], capture_output=True,
                            env={**os.environ, "TRACE": str(trace), "ACK": ack,
                                 "STATE": state, "REASON": reason}, timeout=5)
    assert result.returncode == expected
    calls = trace.read_text().splitlines()
    assert calls[0] == 'typed_request /visual_search_controller/start'
    assert sum('typed_request' in call for call in calls) == 1
    assert len(calls) == (1 if ack == "False" else 2 if expected == 0 else 3)
    if expected == 0:
        assert calls[-1].endswith('/brain_robot_visual_control/state')
    elif ack == "True":
        assert reason.encode() in result.stderr


@pytest.mark.parametrize("state", ["PREPARE", "UNKNOWN", "NOT_ALIGN", "ALIGN_FAULT"])
def test_start_never_accepts_prepare_or_unknown_even_with_stale_success_reason(tmp_path, state):
    trace = tmp_path / "trace"
    mock = r'''
request_trigger_reply() { printf 'typed_request %s\n' "$1" >> "$TRACE"; }
timeout() {
  printf '%s\n' "$*" >> "$TRACE"
  if [[ "$1" == -k ]]; then shift 2; fi
  shift; "$@"
}
sleep() { SECONDS=$((SECONDS + 1)); }
ros2() {
  if [[ "$1" == service ]]; then printf 'success=True\n';
  elif [[ "${*: -1}" == /brain_robot_visual_control/state ]]; then printf 'data: %s\n' "$STATE";
  else printf 'data: OBSERVE_POSE_REACHED\n'; fi
}
'''
    result = subprocess.run(["bash", "-c", mock + function("start_visual_sequence") +
                             "\nstart_visual_sequence"], capture_output=True,
                            env={**os.environ, "TRACE": str(trace), "STATE": state,
                                 "BRAIN_ROBOT_PREPARE_WAIT_SECONDS": "2"}, timeout=5)
    assert result.returncode == 1
    assert sum('typed_request' in c for c in trace.read_text().splitlines()) == 1
    assert '/reason' not in trace.read_text()


@pytest.mark.parametrize("final", ["ALIGN", "'ALIGN'", '"ALIGN"', "GRASP_READY"])
def test_prepare_then_advanced_state_does_not_require_missed_observe_reason(tmp_path, final):
    trace = tmp_path / "trace"
    mock = r'''
request_trigger_reply() { printf 'typed_request %s\n' "$1" >> "$TRACE"; }
timeout() {
  printf '%s\n' "$*" >> "$TRACE"
  if [[ "$1" == -k ]]; then shift 2; fi
  shift; "$@"
}
sleep() { SECONDS=$((SECONDS + 1)); }
ros2() {
  if [[ "$1" == service ]]; then printf 'success=True\n';
  elif [[ "${*: -1}" == /brain_robot_visual_control/state ]]; then
    if [[ $(grep -c 'topic echo' "$TRACE") == 1 ]]; then printf 'data: PREPARE\n';
    else printf 'data: %s\n' "$FINAL"; fi
  else printf 'data: TARGET_ACQUIRED\n'; fi
}
'''
    result = subprocess.run(["bash", "-c", mock + function("start_visual_sequence") +
                             "\nstart_visual_sequence"], capture_output=True,
                            env={**os.environ, "TRACE": str(trace), "FINAL": final,
                                 "BRAIN_ROBOT_PREPARE_WAIT_SECONDS": "3"}, timeout=5)
    assert result.returncode == 0
    calls = trace.read_text().splitlines()
    assert len(calls) == 3
    assert sum('typed_request' in c for c in calls) == 1
    assert '/reason' not in trace.read_text()


def test_log_writer_stays_append_after_guard_truncation(tmp_path):
    assert 'setsid "$@" >>"$logfile" 2>&1 &' in function("start_group")
    path = tmp_path / "live.log"
    descriptor = os.open(path, os.O_CREAT | os.O_WRONLY | os.O_APPEND, 0o600)
    try:
        os.write(descriptor, b"previous CAN evidence\n")
        os.truncate(path, 0)
        os.write(descriptor, b"new CAN evidence\n")
    finally:
        os.close(descriptor)
    assert path.read_bytes() == b"new CAN evidence\n"


@pytest.mark.parametrize("grasp,visual,expected,returns_home", [
    ("IDLE", "FAULT", 1, False),
    ("IDLE", "'FAULT'", 1, False),
    ("IDLE", '"FAULT"', 1, False),
    ("FAULT_GRIPPER", "SEARCH", 1, False),
    ("RELEASE_COMPLETE_HOLDING_SAFE_RETREAT", "GRASP_READY", 0, True),
])
def test_early_search_fault_does_not_wait_at_idle_or_disable(tmp_path, grasp, visual, expected, returns_home):
    trace = tmp_path / "trace"
    mock = r'''
record_return_intent() { :; }
return_stage_record() { :; }
timeout() { if [[ "$1" == -k ]]; then shift 2; fi; shift; "$@"; }
center_process_healthy() { return 0; }
ros2() {
  case "$*" in
    *brain_robot_grasp/state*) printf 'data: %s\n' "$GRASP";;
    *visual_control/state*) printf 'data: %s\n' "$VISUAL";;
    *visual_control/reason*) printf 'data: CENTER_SEARCH_NOT_REACHED_NO_FULL_SWEEP\n';;
  esac
}
reset_zero_sequence() { printf 'return_home\n' >> "$TRACE"; }
disable_after_confirmed_reset() { printf 'disable_after_home\n' >> "$TRACE"; }
'''
    result = subprocess.run(["bash", "-c", mock + function("wait_for_grasp_release_and_finalize") +
                             "\nwait_for_grasp_release_and_finalize"], capture_output=True,
                            env={**os.environ, "TRACE": str(trace), "GRASP": grasp,
                                 "VISUAL": visual, "BRAIN_ROBOT_GRASP_WAIT_SECONDS": "2"}, timeout=5)
    assert result.returncode == expected
    assert trace.exists() == returns_home
    if returns_home:
        assert trace.read_text().splitlines() == ["return_home", "disable_after_home"]
    elif grasp == "IDLE":
        assert b"CENTER_SEARCH_NOT_REACHED_NO_FULL_SWEEP" in result.stderr
