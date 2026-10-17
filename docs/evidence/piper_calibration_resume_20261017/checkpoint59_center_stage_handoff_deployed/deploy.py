"""Approved two-file deployment only: no ROS/device/controller operations."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parent
FIX = Path('/home/johnwick/brain_robot_logs/center_handoff_fix_20261018.lfzrOW')
REPO = Path('/mnt/hgfs/ub')
RUNTIME = Path('/home/johnwick/piper_ws')
SOURCE = REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
TARGET_SOURCE = RUNTIME/'src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
BINARY = FIX/'build_release/grasp_lift_executor'
TARGET_BINARY = RUNTIME/'build/brain_robot_pick_place/grasp_lift_executor'
INSTALLED = RUNTIME/'install/brain_robot_pick_place/lib/brain_robot_pick_place/grasp_lift_executor'
NEW_SOURCE = '5e0a0de45ed15598e37d0bfcc050ef56f6307d043813dedf9c4e034e71804212'
NEW_BINARY = 'e15a3d3627dc3335fa641c1d807ab264d832edd74ca6fd62ea5dc37fc23686da'
OLD_SOURCE = 'c52ff7403ca3f904c2dc87c1ab3dad8ce224168027ce273d5ed86673a428c6d2'
OLD_BINARY = '87ddb3d750b55b26bdba14cc75c82923de8741318442c46d4b7f8f7443ffd001'
UNCHANGED = {
    Path('/home/johnwick/start_brain_robot_cube_real.sh'):
        '9f56f39af22d48fe88c1a32e9d4ee97842d20c70e1ee690e272c46198734842d',
    RUNTIME/'build/brain_robot_pick_place/visual_search_controller':
        '320985da18c2bfb6464d7219421e81e7ecdd24c1a5ab3de7780a1c3d6f02804f',
    RUNTIME/'build/brain_robot_pick_place/cup_detector_node':
        'e0901c3cde25833088893ca736d8f975f924ec2be9667d3a927197e075a27088',
    REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/test_near_depth_wiring.py':
        'cf1b8767eca54ebca4e47c4986b60a2c8c42e1ba66417652b16fbc83476618cd'}

def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def check(path, expected):
    assert digest(path) == expected, f'Unexpected baseline: {path}'

def process_check():
    # Same bounded-field policy as the prior deployment: no full command dump.
    names = {'grasp_lift_executor', 'cup_detector_node', 'visual_search_controller',
             'move_group', 'component_container', 'component_container_mt',
             'piper_ctrl_single_node', 'piper_ctrl_single_node.py', 'piper_read_slave_joint',
             'piper_read_slave_joint.py', 'joint_state_adapter.py', 'piper_jog_adapter.py',
             'start_brain_robot_cube_real.sh'}
    truncated = {name[:15] for name in names}
    busy, unreadable_exe = [], []
    other_uid_count = 0
    for process in Path('/proc').iterdir():
        if not process.name.isdigit():
            continue
        try:
            status = (process/'status').read_text()
            uid = int(next(x for x in status.splitlines() if x.startswith('Uid:')).split()[1])
            comm = (process/'comm').read_text().strip()
            if uid != os.getuid():
                other_uid_count += 1
                assert comm not in truncated, f'Other-UID runtime process: {process.name}/{comm}'
                continue
            args = (process/'cmdline').read_bytes().split(b'\0')
            tokens = {Path(a.decode(errors='replace')).name for a in args if a}
            try:
                executable = (process/'exe').resolve(strict=True).name
            except PermissionError:
                executable = ''
                unreadable_exe.append([int(process.name), comm])
            if comm in truncated or executable in names or tokens.intersection(names):
                busy.append([int(process.name), comm])
        except (FileNotFoundError, ProcessLookupError):
            continue
    assert not busy, f'Active runtime processes: {busy}'
    return {'active_matching_runtime_processes': busy,
            'other_uid_processes_checked_by_comm_only': other_uid_count,
            'current_uid_unreadable_exe_checked_by_comm_and_tokens': unreadable_exe}

report = {'authorization': '确认：仅部署，不实机', 'started': datetime.datetime.now().astimezone().isoformat(),
          'mutated_runtime_paths': [], 'started_nodes': False, 'devices_opened': False,
          'motion_or_gripper_commands': False, 'physical_success_verified': False,
          'phase': 'preflight', 'success': False}
try:
    tests = ET.parse(FIX/'tests_green_final.xml').getroot()
    assert (int(tests.attrib['tests']), int(tests.attrib['failures']), int(tests.attrib['errors'])) == (103, 0, 0)
    assert json.loads((FIX/'scope.json').read_text())['passed']
    check(SOURCE, NEW_SOURCE)
    check(FIX/'pick/src/grasp_lift_executor.cpp', NEW_SOURCE)
    check(BINARY, NEW_BINARY)
    check(TARGET_SOURCE, OLD_SOURCE)
    check(TARGET_BINARY, OLD_BINARY)
    for path, expected in UNCHANGED.items():
        check(path, expected)
    assert INSTALLED.is_symlink() and INSTALLED.resolve(strict=True) == TARGET_BINARY
    assert not TARGET_SOURCE.is_symlink() and not TARGET_BINARY.is_symlink()
    with BINARY.open('rb') as stream:
        assert stream.read(4) == b'\x7fELF'
    dependencies = subprocess.run(['ldd', str(BINARY)], capture_output=True, text=True, check=True)
    assert 'not found' not in dependencies.stdout
    report['process_preflight'] = process_check()
    report['reused_offline_tests'] = {'tests': 103, 'failures': 0, 'errors': 0}
    backup = ROOT/'before_runtime'
    assert not backup.exists()
    backup.mkdir()
    shutil.copy2(TARGET_SOURCE, backup/'grasp_lift_executor.cpp')
    shutil.copy2(TARGET_BINARY, backup/'grasp_lift_executor')
    check(backup/'grasp_lift_executor.cpp', OLD_SOURCE)
    check(backup/'grasp_lift_executor', OLD_BINARY)
    report['backup'] = str(backup)
    report['phase'] = 'backup_complete'
    report['process_before_replace'] = process_check()
    for source, target, old, new in ((SOURCE, TARGET_SOURCE, OLD_SOURCE, NEW_SOURCE),
                                    (BINARY, TARGET_BINARY, OLD_BINARY, NEW_BINARY)):
        check(target, old)
        staged = target.with_name(target.name+'.center_handoff59.new')
        assert not staged.exists()
        shutil.copy2(source, staged)
        check(staged, new)
        os.replace(staged, target)
        report['mutated_runtime_paths'].append(str(target))
        check(target, new)
    assert INSTALLED.resolve(strict=True) == TARGET_BINARY
    check(INSTALLED, NEW_BINARY)
    for path, expected in UNCHANGED.items():
        check(path, expected)
    deployed_deps = subprocess.run(['ldd', str(INSTALLED)], capture_output=True, text=True, check=True)
    assert 'not found' not in deployed_deps.stdout
    report.update({'success': True, 'phase': 'verified', 'source_sha256': digest(TARGET_SOURCE),
                   'installed_elf_sha256': digest(INSTALLED), 'installed_resolves_to': str(INSTALLED.resolve()),
                   'unchanged_sha256': {str(path): digest(path) for path in UNCHANGED},
                   'deployed_dependencies_resolved': True})
except Exception as error:
    report['error'] = f'{type(error).__name__}: {error}'
    raise
finally:
    report['finished'] = datetime.datetime.now().astimezone().isoformat()
    (ROOT/'deployment.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
    print(json.dumps(report, ensure_ascii=False))
