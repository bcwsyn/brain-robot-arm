"""Verify scoped offline implementation and unchanged deployed/user files."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BEFORE = ROOT/'before_canonical'
AFTER = ROOT/'pick'
REPO = Path('/mnt/hgfs/ub')

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def split_observe(text):
    begin = text.index('  bool ObserveLockedTarget(')
    end = text.index('\n  bool ReadVisualBox(', begin)
    return text[:begin], text[begin:end], text[end:]

old = split_observe((BEFORE/'grasp_lift_executor.cpp').read_text())
new = split_observe((AFTER/'src/grasp_lift_executor.cpp').read_text())
checks = {
    'executor_only_ObserveLockedTarget_changes': old[0] == new[0] and old[2] == new[2],
    'actual_behavior_owner_changed': old[1] != new[1],
}
for relative, expected in {
    'src/grasp_lift_executor.cpp': 'c52ff7403ca3f904c2dc87c1ab3dad8ce224168027ce273d5ed86673a428c6d2',
    'test/test_near_depth_executor.cpp': '5388cd58dade8f0c160a94ab1c1c193c9c6145100736be9b5172a6620f662c35',
}.items():
    checks['backup_'+relative] = digest(BEFORE/Path(relative).name) == expected
for path, expected in {
    '/home/johnwick/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp':
        'c52ff7403ca3f904c2dc87c1ab3dad8ce224168027ce273d5ed86673a428c6d2',
    '/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor':
        '87ddb3d750b55b26bdba14cc75c82923de8741318442c46d4b7f8f7443ffd001',
    '/home/johnwick/start_brain_robot_cube_real.sh':
        '9f56f39af22d48fe88c1a32e9d4ee97842d20c70e1ee690e272c46198734842d',
    str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/test_near_depth_wiring.py'):
        'cf1b8767eca54ebca4e47c4986b60a2c8c42e1ba66417652b16fbc83476618cd',
}.items():
    checks['unchanged_'+path] = digest(Path(path)) == expected
# No configuration, geometry, detector, fitter, headers or entry changes.
canonical = REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place'
extras = []
for candidate in AFTER.rglob('*'):
    if not candidate.is_file():
        continue
    relative = candidate.relative_to(AFTER)
    if str(relative) in ('src/grasp_lift_executor.cpp', 'test/test_near_depth_executor.cpp'):
        continue
    original = canonical/relative
    if not original.is_file() or digest(original) != digest(candidate):
        extras.append(str(relative))
checks['no_extra_package_changes'] = not extras
report = {'checks': checks, 'extra_paths': extras, 'passed': all(checks.values()),
          'changed_source_sha256': digest(AFTER/'src/grasp_lift_executor.cpp'),
          'changed_test_sha256': digest(AFTER/'test/test_near_depth_executor.cpp'),
          'physical_grasp_verified': False, 'deployed': False}
(ROOT/'scope.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
print(json.dumps(report, ensure_ascii=False))
assert report['passed']
