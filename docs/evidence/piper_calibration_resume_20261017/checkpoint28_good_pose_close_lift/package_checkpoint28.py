"""Package bounded original evidence and measured outcome, not production edits."""
from pathlib import Path
import hashlib
import json
import shutil
import tarfile

root=Path(__file__).resolve().parent
public=Path('/mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint28_good_pose_close_lift')
sha=lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
read=lambda p: json.loads(p.read_text())
report={'pre_close_checkpoint_commit':'5d18e83',
        'operator_request':'先不闭爪，记录此刻情况，这个位置就非常好非常适合闭爪，记录完之后就可以执行闭爪并抬升',
        'private_root':str(root),'production_changed':False,
        'physical_lift_confirmed_by_operator':True,
        'physical_lift_operator_quote':'已离桌并稳定夹住',
        'physical_grip_depth_independently_measured_mm':None,
        'not_a_completed_autonomous_one_key_cycle':True,
        'formal_calibration_not_accepted':True,
        'requested_gripper_motor_torque_Nm':.5,
        'actual_contact_force_N':None,
        'diagnostic_total_wall_time_s':None,
        'claim_speedup':False}
report['measured_command_results']={
    'pre_record_sdk':{'returncode':2,'elapsed_s':6.494023},
    'first_camera_record':{'returncode':2,'elapsed_s':26.211488},
    'V4L2_prime':{'returncode':0,'elapsed_s':.906228},
    'camera_record_retry':{'returncode':0,'elapsed_s':3.923698},
    'original_close_entry':{'returncode':1,'elapsed_s':104.779013,'meaning':'original contact candidate terminal contract, no lift'},
    'post_close_sdk':{'returncode':2,'elapsed_s':6.422372},
    'post_lift_sdk':{'returncode':2,'elapsed_s':6.324847},
    'lift_entry':{'returncode':0,'elapsed_s':49.959634},
    'bounded_capture':{'returncode':0,'elapsed_s':182.967294,'meaning':'natural 180-second capture budget reached, not a control stop'},
}
report['good_pose_record']=read(root/'record_retry/good_pose_record.json')
assert report['good_pose_record']['error'] is None
report['close_entry_preflight']=read(root/'close_entry_preflight.json')
report['final_owner_check']=read(root/'final_owner_check.json')
assert report['final_owner_check']['matching_source_count']==0
before=read(root/'production_before.json')['production_SHA_before']
after={p:sha(Path(p)) for p in before}
assert before==after
report['production_SHA_before']=before;report['production_SHA_after']=after
report['SDK_snapshots']={}
for name in ['pre_record_sdk','post_close_sdk','post_lift_sdk']:
    p=root/(name+'.json')
    if not p.exists():continue
    d=read(p);fresh=[s for s in d['samples'] if s['fresh_after_passive_connection']]
    report['SDK_snapshots'][name]={'quality':d.get('quality'),'last_fresh_sample':fresh[-1] if fresh else None}
if 'post_close_sdk' in report['SDK_snapshots']:
    a=report['SDK_snapshots']['pre_record_sdk']['last_fresh_sample']['q_driver_rad']
    b=report['SDK_snapshots']['post_close_sdk']['last_fresh_sample']['q_driver_rad']
    report['close_signed_q_delta_rad']=[y-x for x,y in zip(a,b)]
rows=[]
idx=root/'close_capture/frames.jsonl'
if idx.exists():rows=[json.loads(s) for s in idx.read_text().splitlines() if s.strip()]
states=[s for s in rows if s.get('kind')=='state']
rgb=[s for s in rows if s.get('kind')=='rgb']
report['recorded_close_states']=states
report['close_rgb_frame_count']=len(rgb)
selected={}
if rgb:
    candidate=[s for s in rgb if 'CONTACT_CANDIDATE_NO_LIFT' in (s.get('state') or '')]
    selected['after_close.png']=Path((candidate[-1] if candidate else rgb[-1])['path'])
    report['after_close_image_row']=candidate[-1] if candidate else rgb[-1]
if (root/'lift20/execution.json').exists():
    d=read(root/'lift20/execution.json')
    report['lift_execution']={k:d.get(k) for k in ['error','requested_delta_base_m','actual_FK_delta_base_m','completed_original_feedback_tolerance','physical_motion_observed_in_feedback','actual_start','arrived_feedback','final_feedback','all_owned_sources_exited','events','elapsed_s','model_SHA256']}
    for phase in ['before','after']:
        im=sorted((root/'lift20').glob(phase+'_*.png'))
        if im:selected[phase+'_lift.png']=im[-1]
if (root/'lift_original_invocation.json').exists():report['lift_original_invocation']=read(root/'lift_original_invocation.json')
images=[]
for name,p in selected.items():
    dst=public/name;shutil.copyfile(p,dst);assert sha(p)==sha(dst)
    images.append({'public':name,'source':str(p),'sha256':sha(p),'bytes':p.stat().st_size})
report['selected_original_images']=images
members=[];omitted=[]
archive=public/'runtime_originals.tar.gz'
with tarfile.open(archive,'w:gz') as tf:
    for p in sorted(root.rglob('*')):
        if not p.is_file() or p.suffix not in ['.json','.jsonl','.log','.py','.sh','.yaml'] or p.name=='package_checkpoint28.py':continue
        if p.stat().st_size>2_000_000:
            omitted.append({'path':str(p),'bytes':p.stat().st_size,'sha256':sha(p),'reason':'large raw stream retained privately, not deleted'})
            continue
        tf.add(p,arcname=str(p.relative_to(root)),recursive=False)
        members.append({'path':str(p.relative_to(root)),'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(archive) as tf:
    for row in members:
        b=tf.extractfile(row['path']).read();assert hashlib.sha256(b).hexdigest()==row['sha256']
report['archive_members']=members;report['large_private_files_not_committed']=omitted
for name in ['post_close_sdk.json','post_lift_sdk.json','close_entry_preflight.json','production_before.json','good_preclose_pose_reference.json','run_original_lift_with_depth.py','record_good_pose.py','prepare_close_entry.py','package_checkpoint28.py','invoked_lift20_source.py']:
    p=root/name
    if p.exists():shutil.copyfile(p,public/name)
(public/'assessment.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
manifest=[{'path':str(p.relative_to(public)),'bytes':p.stat().st_size,'sha256':sha(p)} for p in sorted(public.iterdir()) if p.is_file() and p.name!='manifest.json']
(public/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
lift=report.get('lift_execution',{})
print(json.dumps({'archive_members':len(members),'large_private_files':len(omitted),'images':[x['public'] for x in images],'states':states[-4:],
                  'lift':{k:lift.get(k) for k in ['error','actual_FK_delta_base_m','physical_motion_observed_in_feedback','all_owned_sources_exited']},
                  'all_public_SHA_verified':True},ensure_ascii=False))
