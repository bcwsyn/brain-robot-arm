#!/usr/bin/env python3
"""Exact-file inactive deployment; no subprocess, ROS initialization or device I/O."""
import hashlib
import json
from pathlib import Path
import shutil
import xml.etree.ElementTree as ET


STAGE = Path(__file__).resolve().parent
WORKSPACE = Path('/home/johnwick/piper_ws')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest() if path.exists() else None


def main():
    for name, count in [('executor_test_O3_udp_allowed.xml', 78), ('profile_tests_v2.xml', 3)]:
        root = ET.parse(STAGE / name).getroot()
        assert len(root.findall('.//testcase')) == count
        assert not root.findall('.//failure') and not root.findall('.//error')
    names = {'grasp_lift_executor', 'cup_detector_node', 'move_group',
             'piper_ctrl_single_node', 'piper_single_ctrl',
             'piper_jog_adapter.py', 'cube_center_node.py'}
    for proc in Path('/proc').iterdir():
        if not proc.name.isdigit():
            continue
        try:
            args = (proc / 'cmdline').read_bytes().decode(errors='replace').split('\0')
        except (FileNotFoundError, PermissionError, ProcessLookupError):
            continue
        assert not any(Path(arg).name in names for arg in args[:2] if arg), proc.name
    plan = json.loads((STAGE / 'deployment_plan.json').read_text())
    assert len(plan['rows']) == 16
    for row in plan['rows']:
        source, target = Path(row['source']), Path(row['target'])
        assert target.resolve().is_relative_to(WORKSPACE.resolve()), target
        assert not target.is_symlink(), target
        assert sha(source) == row['after_sha256'], source
        assert sha(target) == row['before_sha256'], target
    backup = STAGE / 'before_runtime'
    backup.mkdir(exist_ok=False)
    for row in plan['rows']:
        target = Path(row['target'])
        if row['before_sha256'] is not None:
            saved = backup / target.relative_to(WORKSPACE)
            saved.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(target, saved)
            assert sha(saved) == row['before_sha256']
    # Validate every source and save every previous version BEFORE the first write.
    (backup / 'manifest.json').write_text(json.dumps(plan, indent=2) + '\n')
    for row in plan['rows']:
        shutil.copy2(row['source'], row['target'])
        assert sha(Path(row['target'])) == row['after_sha256']
    for name in ('grasp_lift_executor', 'cup_detector_node'):
        installed = WORKSPACE / 'install/brain_robot_pick_place/lib/brain_robot_pick_place' / name
        assert installed.resolve() == WORKSPACE / 'build/brain_robot_pick_place' / name
        assert installed.stat().st_mode & 0o111
    for tail in ('config/cube_task_real.yaml', 'launch/cube_visual_search.launch.py'):
        installed = WORKSPACE / 'install/brain_robot_ball_pick/share/brain_robot_ball_pick' / tail
        assert installed.resolve() == WORKSPACE / 'src/brain_robot_ball_pick' / tail
    result = {'deployed_paths': plan['rows'], 'all_hashes_verified': True,
              'hardware_started': False, 'motion_commands_sent': False,
              'backup': str(backup), 'entrypoint_changed': False}
    (STAGE / 'deployment_verified.json').write_text(json.dumps(result, indent=2) + '\n')
    print(json.dumps({'deployed_paths': 16, 'all_hashes_verified': True,
                      'hardware_started': False, 'backup': str(backup)}))


if __name__ == '__main__':
    main()
