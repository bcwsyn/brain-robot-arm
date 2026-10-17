"""Final offline verification; not a hardware success/deployment claim."""
import hashlib
import json
from pathlib import Path
import subprocess
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parent

def suite(path):
    tree = ET.parse(path).getroot()
    return {'tests': int(tree.attrib['tests']), 'failures': int(tree.attrib['failures']),
            'errors': int(tree.attrib['errors']), 'time_s': float(tree.attrib['time']),
            'failed_names': [c.attrib['name'] for c in tree.iter('testcase') if c.findall('failure')]}

red = suite(ROOT/'tests_red.xml')
initial_green = suite(ROOT/'tests_green.xml')
green = suite(ROOT/'tests_green_final.xml')
assert red['tests'] == 8 and red['failures'] == 4 and red['errors'] == 0
assert initial_green['tests'] == 103 and initial_green['failures'] == 1
assert green['tests'] == 103 and green['failures'] == green['errors'] == 0
scope = json.loads((ROOT/'scope.json').read_text())
assert scope['passed']
binary = ROOT/'build_release/grasp_lift_executor'
assert binary.is_file()
release_flags = (ROOT/'build_release/CMakeFiles/grasp_lift_executor.dir/flags.make').read_text()
test_flags = (ROOT/'build_test/CMakeFiles/near_depth_executor_test.dir/flags.make').read_text()
assert 'CXX_FLAGS = -O3 -DNDEBUG' in release_flags
assert 'CXX_FLAGS = -O0 -g0 -DNDEBUG' in test_flags
dependencies = subprocess.run(['ldd', str(binary)], text=True, capture_output=True, check=True)
assert 'not found' not in dependencies.stdout
report = {
    'baseline_commit': '54657e3', 'authorization': '同意：局部代码修改及离线验证，不部署、不实机',
    'red_actual_method_tests': red, 'green_actual_method_tests': green,
    'initial_green_before_fixture_correction': initial_green,
    'fixture_correction': 'Static fixture TF remains after Buffer.clear (separate pure Buffer '
        'probe confirmed). Inject actually absent camera frame; EXPECT_FALSE and production '
        'TF lookup/rejection are unchanged.',
    'red_test_limit': '8-case subset; not the full augmented suite',
    'green_test_scope': 'Original 93 + 10 new actual executor-method cases; '
        'PairMode fixture moved from active motion to settled measurement boundary, '
        'original pair assertions retained',
    'builds': {'method_tests_flags': '-O0 -g0 -DNDEBUG',
               'production_target_flags': '-O3 -DNDEBUG',
               'production_target': 'grasp_lift_executor only; private isolated output',
               'production_elf_sha256': hashlib.sha256(binary.read_bytes()).hexdigest()},
    'scope': scope, 'runtime_modified': False, 'devices_opened': False,
    'release_link_dependencies_resolved': True,
    'physical_grasp_verified': False, 'goal_complete': False,
    'semantic_checks': [
        'Coarse executing step consumes its prior model, not new depth/centre',
        'Settled next measurement still requires its own exact centre unless original quality handoff',
        'Low-support qualified frame reaches original Declined without impossible centre wait',
        'Freeze needs original three reliable measurements, current RGB identity and real feedback',
        'Frozen source/centre/seed stamps remain unchanged by later depth/centre',
        'Missing seed, lost identity, missing feedback, stale RGB, missing exact TF, cancellation, '
        'prediction age/travel bounds still reject'],
    'limits': ['Synthetic memory/TF/image inputs in isolated ROS domain78, not physical evidence',
               'Current runtime remains old source/ELF; do not assume original entry has this fix',
               'No new movement authorization; no deployment, arm or gripper operation'],
    'next': 'Review/publish canonical source and evidence only; deployment and physical trial need separate approval'}
for old, new, name in (
        (ROOT/'before_canonical/grasp_lift_executor.cpp', ROOT/'pick/src/grasp_lift_executor.cpp',
         'executor.diff'),
        (ROOT/'before_canonical/test_near_depth_executor.cpp', ROOT/'pick/test/test_near_depth_executor.cpp',
         'tests.diff')):
    # Zero-context unified diff avoids context-only blank lines being flagged
    # as trailing whitespace when the review artifact itself is committed.
    diff = subprocess.run(['diff', '-U0', str(old), str(new)], text=True, capture_output=True)
    assert diff.returncode == 1
    (ROOT/name).write_text(diff.stdout)
(ROOT/'verification.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
print(json.dumps({k: report[k] for k in ('red_actual_method_tests', 'green_actual_method_tests',
    'runtime_modified','physical_grasp_verified')}, ensure_ascii=False))
