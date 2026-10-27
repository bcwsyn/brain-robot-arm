"""Offline startup-order/regression tests; never connect to ROS or hardware."""
import importlib.util
import os
from pathlib import Path
import subprocess

import pytest


ROOT = Path(__file__).parents[1]
HELPER = ROOT / 'scripts/check_startup_graph.py'
SCRIPT = Path(os.environ.get('BRAIN_ROBOT_STARTUP_SCRIPT_UNDER_TEST',
                             Path.home() / 'start_brain_robot_cube_real.sh'))
spec = importlib.util.spec_from_file_location('startup_graph', HELPER)
graph = importlib.util.module_from_spec(spec)
spec.loader.exec_module(graph)


def function(name):
    source = SCRIPT.read_text()
    start = source.index(name + '() {')
    return source[start:source.index('\n}\n', start) + 3]


class FakeGraph:
    def __init__(self):
        self.nodes = []
        self.services = []

    def get_node_names_and_namespaces(self):
        return self.nodes

    def get_service_names_and_types(self):
        return [(name, ['std_srvs/srv/Trigger']) for name in self.services]


def test_all_requirements_must_exist_together_not_accumulate():
    node = FakeGraph()
    node.nodes = [('first', '/')]
    assert graph.missing_requirements(node, ['/first', '/camera/second'], []) == {
        'nodes': ['/camera/second'], 'services': []}
    node.nodes = [('second', '/camera')]
    assert graph.missing_requirements(node, ['/first', '/camera/second'], []) == {
        'nodes': ['/first'], 'services': []}
    node.nodes.append(('first', '/'))
    assert graph.missing_requirements(node, ['/first', '/camera/second'], ['/arm']) == {
        'nodes': [], 'services': ['/arm']}


@pytest.mark.parametrize('becomes_ready,expected', [(True, True), (False, False)])
def test_wait_is_event_driven_and_bounded(becomes_ready, expected):
    node = FakeGraph()
    now = [0.0]
    spins = []

    def spin(_node, timeout_sec):
        spins.append(timeout_sec)
        now[0] += timeout_sec
        if becomes_ready:
            node.nodes = [('ready', '/')]
            node.services = ['/ready']

    passed, missing = graph.wait_until_ready(
        node, ['/ready'], ['/ready'], .3, spin, lambda: True, lambda: now[0])
    assert passed is expected
    assert 0 < len(spins) <= 4
    assert now[0] <= .3
    assert bool(any(missing.values())) is not expected


def test_shutdown_never_reports_ready():
    assert not graph.wait_until_ready(
        FakeGraph(), [], [], 1, None, lambda: False)[0]


def test_helper_has_no_publishers_clients_or_shell_calls():
    source = HELPER.read_text()
    for forbidden in ('create_publisher', 'create_client', 'subprocess', 'os.system'):
        assert forbidden not in source


@pytest.mark.parametrize('check_only', ['0', '1'])
def test_complete_worker_keeps_all_data_and_scene_gates_before_motion(tmp_path, check_only):
    # Execute the real whole worker with inert shell fakes. Every helper below
    # only records names. There is no ROS executable or hardware connection.
    trace = tmp_path / 'trace'
    mock = r'''
set -euo pipefail
SECONDS=0
P4_OPEN_LOOP=0 DEPTH_ONLY_TARGET=0 P4_GRIPPER_TEST_ONLY=0
GENTLE_GRIPPER=1 RESUME_CURRENT_POSE=0 FROZEN_RESUME_INPUT=''
STOP_AFTER_TARGET_ACQUIRED=0 MOVEIT_SCENE_PATCH_DIR=/fake/patch
LOG_DIR=/fake/log
mark() { printf '%s\n' "$*" >> "$TRACE"; }
for name in validate_current_pose_resume_mode validate_p4_mode check_support_scene_config \
 check_center_python_environment verify_moveit_scene_runtime prepare_logs check_disk_headroom \
 start_log_guard stop_stale_visual_stack stop_stale_low_level_stack configure_can \
 start_can_health_guard start_astra_camera start_rgb_camera start_camera_health_guard \
 wait_for_joint_feedback wait_for_startup_graph wait_for_actual_frame \
 wait_for_tf_validated_pointcloud wait_for_filtered_pointcloud apply_support_scene \
 run_automatic_sequence start_startup_session stop_startup_session startup_mark \
 check_startup_driver_mode check_startup_final; do
 eval "$name() { mark $name \"\$@\"; }"
done
node_exists() { return 1; }
start_group() { mark start_group "$1"; }
timeout() { printf 'Boolean value is: True\n'; }
'''
    result = subprocess.run(['bash', '-c', mock + function('run_cube_attempt') +
                             '\nrun_cube_attempt'], capture_output=True, text=True,
                            env={**os.environ, 'TRACE': str(trace),
                                 'STARTUP_CHECK_ONLY': check_only}, timeout=3)
    assert result.returncode == 0, result.stderr
    calls = trace.read_text().splitlines()
    assert calls.count('stop_stale_visual_stack') == 1
    assert calls.count('start_group visual_stack') == 1
    assert calls.index('wait_for_joint_feedback /joint_states') < calls.index('start_group visual_stack')
    assert calls.index('start_group visual_stack') < calls.index('start_astra_camera')
    ready = next(call for call in calls if call.startswith('wait_for_startup_graph visual_ready'))
    for requirement in ('/move_group', '/servo_node', '/piper_jog_adapter',
                        '/grasp_lift_executor', '/cube_center_estimator',
                        '/depth_cube_probe', '/pointcloud_tf_gate',
                        '/piper_jog_adapter/arm', '/visual_search_controller/reset',
                        '/grasp_lift_executor/execute'):
        assert requirement in ready
    for gate in ('wait_for_actual_frame /camera/depth/image_raw 深度图像',
                 'wait_for_actual_frame /camera/color/image_raw RGB 图像',
                 'wait_for_joint_feedback /piper_moveit_joint_states',
                 'wait_for_tf_validated_pointcloud', 'apply_support_scene',
                 'wait_for_actual_frame /camera/color/image_raw 识别窗口的真实 RGB 输入'):
        assert gate in calls
        if check_only == '0':
            assert calls.index(gate) < calls.index('run_automatic_sequence')
    assert ('run_automatic_sequence' in calls) == (check_only == '0')
    assert not any(call.startswith('wait_for_actual_frame /brain_robot_vision/debug_image')
                   for call in calls)
    assert '[耗时]' in result.stdout


@pytest.mark.parametrize('rc', [0, 2, 124])
def test_graph_checker_exit_never_masked(tmp_path, rc):
    helper = tmp_path / 'check_startup_graph.py'
    helper.write_text('')
    mock = r'''
set -euo pipefail
PIDS=() WAIT_SECONDS=1
fail() { echo "$*" >&2; exit 1; }
center_process_healthy() { return 0; }
start_group() {
  local tag="$1"
  printf 'fake readonly checker\n' > "$LOG_DIR/$tag.log"
  (exit "$CHECK_RC") &
  PIDS+=("$!")
}
'''
    result = subprocess.run(['bash', '-c', mock + function('wait_for_startup_graph') +
                             '\nwait_for_startup_graph ready --node /example'],
                            capture_output=True, text=True, timeout=3,
                            env={**os.environ, 'SCRIPT_DIR': str(tmp_path),
                                 'LOG_DIR': str(tmp_path), 'CHECK_RC': str(rc)})
    assert result.returncode == (0 if rc == 0 else 1)
    assert 'fake readonly checker' in result.stdout
