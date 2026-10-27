import ast
import importlib.util
import os
from pathlib import Path
import subprocess
import pytest

source = Path(__file__).resolve().parents[1] / 'scripts/check_image_frames.py'
spec = importlib.util.spec_from_file_location('image_frame_check', source)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)
ENTRY = Path.home() / 'start_brain_robot_cube_real.sh'

def function(name):
    text = ENTRY.read_text()
    start = text.index(name + '() {')
    return text[start:text.index('\n}', start)+2]

def image(w, topic='rgb', at=0, age=0, width=2, height=2, step=6, data=12):
    now = int((100 + at)*1e9)
    return w.observe(topic, width, height, step, data, now-int(age*1e9), now, at)

def test_actual_frame_is_required_not_a_topic_name():
    w = module.FrameWindow(['rgb'])
    assert not w.ready(0)
    assert image(w)

def test_both_inputs_required():
    w = module.FrameWindow(['rgb', 'depth'])
    assert not image(w)
    assert image(w, 'depth', .1)

@pytest.mark.parametrize('kw', [dict(width=0), dict(height=0), dict(step=0),
                               dict(step=1), dict(data=0), dict(data=11)])
def test_empty_or_inconsistent_images_rejected(kw):
    w = module.FrameWindow(['rgb'])
    assert not image(w, **kw)
    assert w.reasons['rgb'] == 'EMPTY_OR_INVALID_IMAGE'

@pytest.mark.parametrize('age', [1.1, -.3, 200])
def test_old_future_or_zero_stamp_rejected(age):
    w = module.FrameWindow(['rgb'])
    assert not image(w, age=age)
    assert w.reasons['rgb'] == 'STALE_OR_FUTURE_IMAGE'

def test_old_first_input_cannot_pair_with_new_second_input():
    w = module.FrameWindow(['rgb', 'depth'])
    assert not image(w, 'depth')
    assert not image(w, 'rgb', at=2)
    assert image(w, 'depth', at=2.1)

def test_invalid_new_input_invalidates_previous_good_one():
    w = module.FrameWindow(['rgb'])
    assert image(w)
    assert not image(w, at=.1, data=0)

def test_depth_quality_is_not_a_new_geometric_center_gate():
    # Only image envelope/freshness is checked; zero/unclear depth pixels are
    # not rejected. Frozen geometry does not require a new successful fit.
    w = module.FrameWindow(['depth'])
    assert image(w, 'depth', step=4, data=8)


def test_bounded_checker_startup_does_not_consume_receive_window(tmp_path):
    # Reproduce slow imports/DDS setup without ROS or hardware: three seconds
    # before the same four-second observation. The old six-second wrapper
    # killed this with 124 instead of preserving the true missing-frame code 2.
    (tmp_path/'check_image_frames.py').write_text(
        'import argparse, time\n'
        'time.sleep(3)\n'
        'p = argparse.ArgumentParser()\n'
        'p.add_argument("--timeout", type=float, required=True)\n'
        'p.add_argument("--topic", action="append", required=True)\n'
        'a = p.parse_args()\n'
        'assert a.timeout == 4\n'
        'assert a.topic == ["/offline_budget_only"]\n'
        'time.sleep(a.timeout)\n'
        'print("NO_FRAME_AFTER_UNCHANGED_RECEIVE_WINDOW", flush=True)\n'
        'raise SystemExit(2)\n')
    script = ('SCRIPT_DIR="$1";\n' + function('check_actual_image_topics') +
              '\ncheck_actual_image_topics --topic /offline_budget_only')
    result = subprocess.run(['bash', '-c', script, 'test', str(tmp_path)],
                            capture_output=True, text=True, timeout=15)
    assert result.returncode == 2, result.stderr
    assert 'NO_FRAME_AFTER_UNCHANGED_RECEIVE_WINDOW' in result.stdout


def test_checker_outer_deadline_remains_finite():
    wrapper = function('check_actual_image_topics')
    assert 'timeout -k 2s 12s' in wrapper
    assert '--timeout 4' in wrapper


@pytest.mark.parametrize('statuses,expected,retried', [
    ('124 0', 0, True), ('137 0', 0, True),
    ('124 2', 2, True), ('124 124', 124, True),
    ('137 137', 137, True), ('2 0', 2, False),
    ('1 0', 1, False), ('139 0', 139, False), ('0 1', 0, False),
])
def test_checker_timeout_repair_is_bounded_and_never_relabels_frames(
        tmp_path, statuses, expected, retried):
    (tmp_path/'check_image_frames.py').write_text('# existence check only\n')
    # Use the real wrapper with a shell-only fake timeout. No process, ROS,
    # camera or robot is started. Record calls to prove no infinite retry.
    setup = ('SCRIPT_DIR="$1"; mock_statuses=($2); calls=0;\n'
             'timeout() { local result="${mock_statuses[calls]}"; '
             'calls=$((calls+1)); return "$result"; }; sleep() { :; };\n')
    script = (setup + function('check_actual_image_topics') +
              '\ncheck_actual_image_topics --topic /offline_only; status=$?; '
              'echo "calls=$calls status=$status"; exit "$status"')
    result = subprocess.run(['bash', '-c', script, 'test', str(tmp_path), statuses],
                            capture_output=True, text=True, timeout=3)
    assert result.returncode == expected, result.stderr
    assert ('CAMERA_CHECK_RETRY' in result.stderr) == retried
    assert ('calls=2' if retried else 'calls=1') in result.stdout


def test_checker_retry_works_with_entry_errexit(tmp_path):
    (tmp_path/'check_image_frames.py').write_text('# existence check only\n')
    script = ('set -Eeuo pipefail; SCRIPT_DIR="$1"; calls=0; '
              'timeout() { calls=$((calls+1)); '
              'if ((calls == 1)); then return 124; fi; return 0; }; '
              'sleep() { :; };\n' + function('check_actual_image_topics') +
              '\ncheck_actual_image_topics --topic /offline_only; '
              '[[ "$calls" == 2 ]]')
    result = subprocess.run(['bash', '-c', script, 'test', str(tmp_path)],
                            capture_output=True, text=True, timeout=3)
    assert result.returncode == 0, result.stderr

@pytest.mark.parametrize('profile', ['0', '1', 'true', 'yes'])
@pytest.mark.parametrize('status', [0, 1, 2])
def test_camera_probe_keeps_status_and_required_topics(profile, status):
    code = ('DEPTH_ONLY_TARGET="$1"; check_actual_image_topics() { echo "$*"; return "$MOCK_STATUS"; };\n')
    result = subprocess.run(['bash', '-c', code+function('camera_has_required_frame')+'\ncamera_has_required_frame', 'test', profile],
                            env={**os.environ, 'MOCK_STATUS': str(status)}, capture_output=True, text=True)
    assert result.returncode == status
    assert '--topic /camera/depth/image_raw' in result.stdout
    assert ('--topic /camera/color/image_raw' in result.stdout) == (profile == '0')

def test_checker_failure_does_not_restart_cameras(tmp_path):
    script = ('LOG_DIR="$1"; camera_has_required_frame() { return 1; };\n'
              'stop_rgb_camera() { echo BAD_RESTART; }; stop_astra_camera() { echo BAD_RESTART; };\n'
              + function('start_camera_health_guard')+'\nstart_camera_health_guard; wait "$CAMERA_HEALTH_PID"')
    result = subprocess.run(['bash', '-c', script, 'test', str(tmp_path)], capture_output=True, text=True, timeout=3)
    assert result.returncode == 1
    log = (tmp_path/'camera_health.log').read_text()
    assert 'CAMERA_MONITOR_FAILED' in log
    assert 'CAMERA_NO_FRAMES' not in log and 'BAD_RESTART' not in log

def test_two_missing_frame_results_keep_original_recovery(tmp_path):
    script = ('LOG_DIR="$1"; DEPTH_ONLY_TARGET=0; camera_has_required_frame() { return 2; };\n'
              'sleep() { :; }; stop_rgb_camera() { echo RGB_STOP; }; stop_astra_camera() { echo DEPTH_STOP; };\n'
              'start_astra_camera() { echo DEPTH_RESTART; exit 0; };\n'
              + function('start_camera_health_guard')+'\nstart_camera_health_guard; wait "$CAMERA_HEALTH_PID"')
    result = subprocess.run(['bash', '-c', script, 'test', str(tmp_path)], capture_output=True, text=True, timeout=3)
    assert result.returncode == 0
    log = (tmp_path/'camera_health.log').read_text()
    assert 'CAMERA_NO_FRAMES' in log and 'DEPTH_RESTART' in log

def test_dead_camera_monitor_fails_task_health(tmp_path):
    code = ('CAMERA_HEALTH_PID=99999999; P4_OPEN_LOOP=0; DEPTH_ONLY_TARGET=0; LOG_DIR="$1";\n'
            + function('center_process_healthy')+'\ncenter_process_healthy')
    result = subprocess.run(['bash','-c',code,'test',str(tmp_path)],capture_output=True,text=True)
    assert result.returncode == 1
    assert '相机监测进程已退出' in result.stderr

@pytest.mark.parametrize('name', ['robot_state_publisher', 'move_group', 'visual_search_controller', 'grasp_lift_executor'])
def test_all_planning_nodes_use_measured_model_joint_states(name):
    launch = Path(__file__).resolve().parents[2] / 'brain_robot_ball_pick/launch/cube_visual_search.launch.py'
    tree = ast.parse(launch.read_text())
    nodes = [n for n in ast.walk(tree) if isinstance(n, ast.Call) and isinstance(n.func, ast.Name) and n.func.id == 'Node']
    matches = []
    for node in nodes:
        keywords = {k.arg:k.value for k in node.keywords}
        if isinstance(keywords.get('name'), ast.Constant) and keywords['name'].value == name:
            matches.append(node)
            assert ('/joint_states','/piper_moveit_joint_states') in ast.literal_eval(keywords['remappings'])
    assert len(matches) == 1
