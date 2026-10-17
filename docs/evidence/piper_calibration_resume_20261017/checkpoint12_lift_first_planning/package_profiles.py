"""Offline archive of lift-first recovery candidates; no physical permission."""
import hashlib,json,shutil,tarfile
from pathlib import Path
ROOT=Path(__file__).resolve().parent;REPO=Path('/mnt/hgfs/ub')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint12_lift_first_planning'
def load(p):return json.loads(p.read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def put(p,obj):
    with p.open('x') as f:json.dump(obj,f,indent=2,ensure_ascii=False,allow_nan=False)
a=load(ROOT/'lift_then_return.json');b=load(ROOT/'wider_profile/lift_then_return.json')
assert a['error'] is None and b['error'] is None
assert all(r['fraction']<.995 for r in a['lift_candidates'])
assert all(r['fraction']==1 and r['all_other_original_task_bounds'] for r in b['lift_candidates'])
assert b['paths'][0]['response']['error_code']['val']==1
assert a['all_owned_sources_exited'] and b['all_owned_sources_exited']
baseline=load(REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint11_new04_B/production_SHA_after.json')
assert all(sha(Path(p))==h for p,h in baseline.items())
summary={'parent_commit':'c37e96f','user_single_J4_collision_constraint_accepted':True,
 'no_CAN_or_execution_publishers_or_real_motion':True,'all_owned_sources_exited':True,
 'production_paths_unchanged':len(baseline),'normal_J4_positive_upper_rad':.8,
 'private_profile_1_01_lift_fractions':[r['fraction'] for r in a['lift_candidates']],
 'private_profile_1_20_lift_candidates':[{k:v for k,v in r.items() if k not in ['raw_response','target_pose']} for r in b['lift_candidates']],
 'from_100mm_raised_return_to_previous_qualified_A':{'MoveIt_error_code':1,
     'points':len(b['paths'][0]['response']['trajectory']['joint_trajectory']['points']),
     'duration':b['paths'][0]['response']['trajectory']['joint_trajectory']['points'][-1]['time_from_start'],
     'goal_actual_q_source':'checkpoint08_confirmed_pair03/paired_sources.json A_q_driver_rad'},
 'tool_base_return_z_range_m':[.15727038779962862,.19909783189848723],
 'actual_physical_finger_clearance_not_certified_by_isolated_model':True,
 'ordinary_task_admission_still_rejected_no_bypass_executed':True,
 'private_planning_upper1_20_not_deployed':True,'code_or_permanent_limit_files_changed':False,
 'proposed_actual_scope_not_yet_approved':'Existing parameters only: one recovery process J4 upper1.20; full-open fixed-orientation +baseZ100mm, settled original RGB check, then original MoveIt/adapter return to previous qualified A; other limits unchanged, no zero/reset/search/grasp/disable, exit restores ordinary0.8.',
 'SDK_actual_snapshot_not_current_freshness':True,'must_replan_from_new_fresh_actual_state_before_real_output':True,
 'calibration_status':'new04 B complete, new04 A missing; qualified training A2/5 and independent07 1/1 unchanged',
 'private_pipeline_elapsed_s':[a['elapsed_s'],b['elapsed_s']],
 'wrapper_elapsed_s':[12.500901,6.665628],
 'child_MoveIt_shutdown_minus11_preserved':[('exit code -11' in (base/'isolated_original_nodes.log').read_text()) for base in (ROOT,ROOT/'wider_profile')]}
put(ROOT/'summary.json',summary)
DEST.mkdir(exist_ok=False)
for name,source in [('summary.json',ROOT/'summary.json'),('profile_1_01.json',ROOT/'lift_then_return.json'),('profile_1_20.json',ROOT/'wider_profile/lift_then_return.json'),('package_profiles.py',ROOT/'package_profiles.py')]:shutil.copyfile(source,DEST/name)
files=[p for p in sorted(ROOT.rglob('*')) if p.is_file()];manifest=[]
with tarfile.open(DEST/'runtime_originals.tar.gz','w:gz') as t:
    for p in files:
        rel=str(p.relative_to(ROOT));t.add(p,arcname=rel,recursive=False);manifest.append({'path':rel,'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(DEST/'runtime_originals.tar.gz','r:gz') as t:
    for r in manifest:
        data=t.extractfile(r['path']).read();assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
put(DEST/'runtime_manifest.json',{'member_count':len(manifest),'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,
 'archive_sha256':sha(DEST/'runtime_originals.tar.gz'),'members':manifest})
print(json.dumps({'archive_members':len(manifest),'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,
 'all_three_lift_candidates_full':True,'return_full':True,'real_motion':False}))
