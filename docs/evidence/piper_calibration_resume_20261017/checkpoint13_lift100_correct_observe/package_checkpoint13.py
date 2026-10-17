"""Preserve actual100mm, target correction, and unqualified A without fitting."""
import hashlib,json,shutil,tarfile
from pathlib import Path
ROOT=Path(__file__).resolve().parent
CORRECT=ROOT/'corrected_default_observe.rkPkO3'
REPO=Path('/mnt/hgfs/ub')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint13_lift100_correct_observe'
def load(p):return json.loads(p.read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def put(p,v):
    with p.open('x') as f:json.dump(v,f,indent=2,ensure_ascii=False,allow_nan=False)

a=load(ROOT/'action_assessment.json');q=load(CORRECT/'A_quality/report.json');f=q['frames']
assert len(f)==60 and q['summary']['good_top_frames']==0
assert all(r['top_error']=='Automatic table annulus has no dominant plane' for r in f)
assert a['same_point_operator_fact']['cube_and_board_same_point_confirmed']
assert a['all_18_production_hashes_unchanged_from_79315bd']
assert load(CORRECT/'calibration_A_candidate/execution.json')['all_owned_sources_exited']
assert load(ROOT/'calibration_A_candidate/execution.json')['all_owned_sources_exited']
summary={'parent_commit':'79315bd','actions':a,
    'A_quality':q['summary'],'native_selected_points_range':[min(r['native_selected_points'] for r in f),max(r['native_selected_points'] for r in f)],
    'original_color_coverage_range':[min(r['color_pixel_coverage'] for r in f),max(r['color_pixel_coverage'] for r in f)],
    'dominant_face_plane_inliers_range':[min(r['plane_inliers'] for r in f),max(r['plane_inliers'] for r in f)],
    'top_error_all60':'Automatic table annulus has no dominant plane',
    'annulus_error_exact_rule':'<60% of measured annulus points within2mm of fitted plane; no threshold change',
    'root_cause_not_yet_separated':'Sampling ROI/physical surrounding geometry/depth plane dispersion; no conclusion from witness alone',
    'corrected_A_acquisition_complete':True,'corrected_A_formal_quality_accepted':False,
    'new04_B_source':'checkpoint11_new04_B/B_portable','new04_same_point_confirmed':True,
    'formal_new04_pair_complete':False,'qualified_training_A':2,'required_training':5,'independent07':1,
    'next_step':'Offline audit measured annulus points/plane support on these saved raw frames; do not resample unchanged failure or relax gates, modify production TF, move cube, or auto-search.',
    'original_observe_configuration_unchanged_and_authoritative':True,
    'previous_pair_A_is_not_default_observation_target':True,
    'offline_analysis_initial_error':'best_window called with samples instead of packet; fixed only private caller, raw SDK and original tool unchanged',
    'full_goal_achieved':False,'autonomous_full_grasp_successes':0,'no_fit_or_production_update':True}
put(ROOT/'checkpoint13_assessment.json',summary)
DEST.mkdir(exist_ok=False)
shutil.copytree(CORRECT/'A_portable_all60',DEST/'A_portable_unqualified60')
for name,p in [('assessment.json',ROOT/'checkpoint13_assessment.json'),('A_quality_report.json',CORRECT/'A_quality/report.json'),
    ('annulus_witness_0001.png',CORRECT/'A_quality/annulus_witness_0001.png'),
    ('operator_same_point.json',ROOT/'operator_same_point.json'),('actual_production_SHA_after.json',ROOT/'actual_production_SHA_after.json'),
    ('lift100_execution.json',ROOT/'execution.json'),('corrected_observe_execution.json',CORRECT/'execution.json'),
    ('initial_before.png',ROOT/'before_05.png'),('raised100.png',ROOT/'raised_05.png'),
    ('wrong_previous_A.png',ROOT/'after_05.png'),('corrected_user_observe.png',CORRECT/'after_05.png'),
    ('package_checkpoint13.py',Path(__file__))]:shutil.copyfile(p,DEST/name)
members=[]
archive=DEST/'runtime_originals.tar.gz'
with tarfile.open(archive,'w:gz') as t:
    for p in sorted(ROOT.rglob('*')):
        if not p.is_file() or 'A_portable_all60' in p.parts:continue
        rel=p.relative_to(ROOT).as_posix();t.add(p,arcname=rel,recursive=False)
        members.append({'path':rel,'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(archive,'r:gz') as t:
    for r in members:
        data=t.extractfile(r['path']).read()
        assert len(data)==r['bytes'] and hashlib.sha256(data).hexdigest()==r['sha256']
put(DEST/'runtime_manifest.json',{'member_count':len(members),'archive_bytes':archive.stat().st_size,
    'archive_sha256':sha(archive),'members':members,'all_members_reread_verified':True,
    'portable_bundle_duplicated_assets_not_in_archive':'A_portable_unqualified60 stored directly; raw capture equivalents are archived'})
print(json.dumps({'archive_members':len(members),'archive_bytes':archive.stat().st_size,'formal_A_accepted':False,
    'native_selected_range':summary['native_selected_points_range'],'plane_inlier_range':summary['dominant_face_plane_inliers_range'],
    'training_qualified':2,'heldout07':1}))
