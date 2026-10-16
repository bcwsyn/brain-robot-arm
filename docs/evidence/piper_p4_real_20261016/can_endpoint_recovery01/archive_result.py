"""Archive this completed finite recovery; never opens a device or controls ROS."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parent
REPO = Path('/mnt/hgfs/ub')
DEST = REPO/'docs/evidence/piper_p4_real_20261016/can_endpoint_recovery01'
previous = json.loads((REPO/'docs/evidence/piper_p4_real_20261016/gripper_only_test01/final_deployment.json').read_text())
checks = []
for row in previous['source_pairs']:
    c = REPO/row['canonical']
    active = Path(row['active'])
    assert c.read_bytes() == active.read_bytes()
    actual = hashlib.sha256(c.read_bytes()).hexdigest()
    assert actual == row['canonical_sha256']
    checks.append({'canonical': str(c), 'active': str(active), 'unchanged_sha256': actual})
for row in previous['protected_sources']:
    c = REPO/row['path']
    active = Path(row['active'])
    assert c.read_bytes() == active.read_bytes()
    actual = hashlib.sha256(c.read_bytes()).hexdigest()
    assert actual == row['unchanged_sha256']
    checks.append({'canonical': str(c), 'active': str(active), 'unchanged_sha256': actual})
for rel in ('include/brain_robot_pick_place/gentle_gripper.hpp', 'test/test_center_gentle.cpp'):
    c = REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place'/rel
    active = Path('/home/johnwick/piper_ws/src/brain_robot_pick_place')/rel
    assert c.read_bytes() == active.read_bytes()
    checks.append({'canonical': str(c), 'active': str(active),
                   'unchanged_this_turn_sha256': hashlib.sha256(c.read_bytes()).hexdigest()})
binary = Path('/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor')
binary_sha = hashlib.sha256(binary.read_bytes()).hexdigest()
assert binary_sha == '61c8e5d185a0778960f591cd63dc35fa731db40e1f4989a6999db327d1996cf5'
driver = Path('/home/johnwick/piper_ros/build/piper/piper/piper_ctrl_single_node.py')
driver_sha = hashlib.sha256(driver.read_bytes()).hexdigest()
assert driver_sha == previous['driver_sha256']
(ROOT/'unchanged_production.json').write_text(json.dumps({'checks': checks,
    'executor_binary_sha256': binary_sha, 'driver_sha256': driver_sha,
    'production_code_or_configuration_changed_this_turn': False}, indent=2)+'\n')
DEST.mkdir(exist_ok=False)
manifest = []
for src in sorted(ROOT.iterdir()):
    if not src.is_file():
        continue
    raw = src.read_bytes()
    if raw[:4] == b'\x7fELF' or src.suffix == '.pyc':
        continue
    target = DEST/src.name
    target.write_bytes(raw)
    assert target.read_bytes() == raw
    manifest.append({'path': src.name, 'runtime_original': str(src), 'bytes': len(raw),
                     'sha256': hashlib.sha256(raw).hexdigest()})
(DEST/'manifest.json').write_text(json.dumps({'files': manifest,
    'count': len(manifest), 'bytes': sum(r['bytes'] for r in manifest),
    'ELF_excluded': True, 'runtime_originals_deleted': False}, indent=2)+'\n')
print(json.dumps({'count': len(manifest), 'bytes': sum(r['bytes'] for r in manifest),
                  'production_unchanged': True, 'binary_sha256': binary_sha}))
