"""Only the auxiliary display prerequisite changes; no hardware calls."""
from pathlib import Path
import subprocess
import pytest

SOURCE = Path('/home/johnwick/start_brain_robot_cube_real.sh')
BEFORE = Path('/home/johnwick/brain_robot_logs/gripper_resume_reuse_20261024.8eSsi5'
              '/before/start_brain_robot_cube_real.sh')
OLD = '  wait_for_actual_frame /brain_robot_vision/debug_image "调试图像"'
NEW = '''  # This display depends on successful RGB-D registration, which may be
  # unavailable at the previous near-grasp pose. Do not deadlock the move to
  # observation on that downstream visualization. Real input, TF, feedback,
  # scene and executor depth/target gates remain independently mandatory.
  wait_for_actual_frame /camera/color/image_raw "识别窗口的真实 RGB 输入"
  echo "[显示] 调试叠图就绪后自动显示；不以深度注册叠图阻塞前往观测位。"'''
FINAL_OLD = '    requirements+=(--image /camera/color/image_raw --image /brain_robot_vision/debug_image)'
FINAL_NEW = '    requirements+=(--image /camera/color/image_raw)'


def normalize_display_dependency(text):
    return text.replace(NEW, OLD).replace(FINAL_NEW, FINAL_OLD)


def test_exact_entry_change_only_auxiliary_display_prerequisite():
    from test_visual_start_reply import normalize_visual_start_patch
    before, after = BEFORE.read_text(), SOURCE.read_text()
    after = normalize_visual_start_patch(after)
    assert before.count(OLD) == after.count(NEW) == 1
    assert before.count(FINAL_OLD) == after.count(FINAL_NEW) == 1
    assert normalize_display_dependency(after) == before


@pytest.mark.parametrize('depth_only', ['0', '1'])
def test_actual_final_gate_never_reintroduces_auxiliary_display(depth_only):
    text = SOURCE.read_text()
    start = text.index('check_startup_final() {')
    actual = text[start:text.index('\n}\n', start)+3]
    mock = '''set -euo pipefail
WAIT_SECONDS=45 P4_OPEN_LOOP=0 GENTLE_GRIPPER=1
startup_session_query() { printf '%s\\n' "$@"; }
fail() { exit 99; }
'''
    result = subprocess.run(['bash','-c',mock+'DEPTH_ONLY_TARGET='+depth_only+'\n'+actual+
        '\ncheck_startup_final --service /apply_planning_scene --node /move_group'],
        capture_output=True,text=True,timeout=3)
    assert result.returncode == 0, result.stderr
    values = result.stdout.splitlines()
    for item in ('45','--joint','/joint_states','/piper_moveit_joint_states',
                 '--image','/camera/depth/image_raw','--tf','--gentle',
                 '--service','/apply_planning_scene','--node','/move_group'):
        assert item in values
    assert '/brain_robot_vision/debug_image' not in values
    assert ('/camera/color/image_raw' in values) == (depth_only == '0')


def test_detector_and_executor_keep_original_depth_admission():
    package = Path(__file__).parents[1]
    detector = (package/'src/cup_detector_node.cpp').read_text()
    assert 'DEPTH_REJECTED_SOFTWARE_REGISTRATION_UNAVAILABLE' in detector
    executor = (package/'src/grasp_lift_executor.cpp').read_text()
    assert 'WaitCoarseDepthView(' in executor and 'FreezeReliableDepthModel(' in executor
    # No substitution of an auxiliary image for camera input/target data.
    assert '/brain_robot_vision/debug_image' not in executor
