"""Read-only scope/wiring check; no ROS or device interfaces."""
from pathlib import Path
import hashlib, json, re, subprocess
root = Path(__file__).resolve().parent
repo = Path('/mnt/hgfs/ub')
rel = 'brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
old = subprocess.check_output(['git', '-C', str(repo), 'show', '2cbd96c:' + rel], text=True)
new = (repo / rel).read_text()
def method(text, name):
    start = re.search(r'^  (?:static )?(?:bool|void) ' + name + r'\(', text, re.M).start()
    brace = text.index('{', start); depth = 1; end = brace + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}'); end += 1
    return text[start:end]
names = ['FreshColorCaptureReferenceCovered', 'LockedRgbCorrection', 'GentleCloseGripper',
         'EnsureRealTopDownLanding', 'FinishGraspAndLift', 'WaitApproachVisualBox',
         'WaitFullVisualBox', 'RgbWaypointReached', 'ExecuteVisualPose',
         'RealTrajectoryWithinLimits']
unchanged = {n: method(old, n) == method(new, n) for n in names}
assert all(unchanged.values()), unchanged
approach = method(new, 'AutomaticRgbApproach')
early = approach.index('FreshFaceInsideJaws()')
assert early < approach.index('const auto desired')
assert 'capture_phase && view.valid' not in approach
assert 'WaitFullVisualBox()' not in approach
assert 'nominal = current' not in approach
assert '!capture_confirmed' in approach
assert 'EnsureRealTopDownLanding(last_goal, last_trajectory)' in approach
paths = ['brain_robot_arm/scripts/start_brain_robot_cube_real.sh',
         'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml',
         'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml',
         'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py',
         'brain_robot_arm/piper_ws/src/brain_robot_pick_place/scripts/piper_jog_adapter.py']
hashes = {}
for path in paths:
    data = (repo / path).read_bytes()
    assert data == subprocess.check_output(['git', '-C', str(repo), 'show', '2cbd96c:' + path]), path
    hashes[path] = hashlib.sha256(data).hexdigest()
report = dict(rollback='2cbd96c', unchanged_methods=unchanged, unchanged_paths_sha256=hashes,
              early_capture_before_next_waypoint=True, full_view_path_hold_removed=True,
              original_landing_and_capture_checks_retained=True)
(root / 'check_scope.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps(report))
