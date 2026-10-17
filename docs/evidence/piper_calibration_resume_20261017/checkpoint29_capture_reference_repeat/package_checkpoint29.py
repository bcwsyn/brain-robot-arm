"""Bounded provenance packaging; no production mutation, ROS or hardware."""
from pathlib import Path
import hashlib,io,json,shutil,sys,tarfile
root=Path(__file__).resolve().parent
public=Path('/mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint29_capture_reference_repeat')
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
read=lambda p:json.loads(p.read_text())
phase=sys.argv[1] if len(sys.argv)>1 else 'prepared'
report={'phase':phase,'archive_is_running_snapshot_not_final':phase!='final','private_root':str(root),'operator_authorization':'确认，自动推进；闭爪另定新中心，其他同意',
 'final_capture_reference_uv':[.5375,.825],'example_pixel_at_320x240':[172,198],
 'observation_center_or_ALIGN_changed':False,'approach_geometry_changed':False,
 'TF_TCP_joint_limits_collision_changed':False,'reference_is_not_new_TCP_calibration':True,
 'formal_calibration_not_accepted':True,'new_autonomous_grasp_success_confirmed':False,
 'diagnostic_total_elapsed_s':None,'claim_speedup':False}
for label,name in [('scope','source_scope_check.json'),('deployment','deployment_verified.json'),('rgb_review','success_rgb_review.json'),
 ('initial_down','return_down/execution.json'),('returned_down','return_down_retry/execution.json'),
 ('initial_open','open_only/execution.json'),('opened','open_original_feedback/execution.json'),
 ('first_replay','isolated_reference_replay/assessment.json'),('second_replay','isolated_reference_replay_uniform/assessment.json'),
 ('final_replay','isolated_reference_replay_final/assessment.json'),('entry_preflight','original_entry_preflight.json')]:
    p=root/name
    if p.exists():
        d=read(p)
        if label in ['initial_down','returned_down','initial_open','opened']:
            keep=['error','opened','actual_FK_delta_base_m','actual_start','arrived_feedback','opened_feedback','final_q_delta_rad','all_owned_sources_exited','events','elapsed_s']
            d={k:d.get(k) for k in keep if k in d}
        report[label]=d
report['measured_command_results']={
 'current_sdk':{'returncode':2,'elapsed_s':6.569502},
 'initial_down':{'returncode':2,'elapsed_s':39.804813},
 'rgb_prime':{'returncode':124,'elapsed_s':8.122298,'continuous_stream_recovery_not_proved':True},
 'returned_down':{'returncode':0,'elapsed_s':41.582051},
 'initial_open':{'returncode':2,'elapsed_s':11.609771,'no_driver_or_adapter_started':True},
 'opened':{'returncode':0,'elapsed_s':33.659672},
 'build':{'returncode':0,'elapsed_s':355.26751},
 'unit_tests':{'returncode':0,'elapsed_s':5.568411,'cases':63},
 'first_replay':{'returncode':2,'elapsed_s':9.305279},
 'second_replay':{'returncode':2,'elapsed_s':11.156453},
 'final_replay':{'returncode':0,'elapsed_s':10.50567}}
for name in ['current_sdk.json','success_rgb_review.json','source_scope_check.json','deployment_verified.json',
             'unit_test_summary.json','replay_capture_reference.py','review_success_rgb.py','run_return_down.py',
             'prepare_original_entry.py','capture_repeat_frames.py','package_checkpoint29.py']:
    p=root/name
    if p.exists():shutil.copyfile(p,public/name)
images=[]
p=root/'return_down_retry/after_02.png'
if p.exists():
    name='returned_before_release.png';shutil.copyfile(p,public/name)
    images.append({'public':name,'source':str(p),'sha256':sha(p)})
idx=root/'run01_capture/frames.jsonl'
if idx.exists():
    text=idx.read_text(); lines=text.splitlines()
    if text and not text.endswith('\n'):lines=lines[:-1]
    rows=[json.loads(s) for s in lines if s.strip()]
    report['run01_states']=[s for s in rows if s.get('kind')=='state']
    rgb=[s for s in rows if s.get('kind')=='rgb'];dbg=[s for s in rows if s.get('kind')=='raw_color_debug']
    report['run01_rgb_count']=len(rgb)
    report['run01_last_rgb_row']=rgb[-1] if rgb else None
    for name,row in [('run01_first_raw.png',rgb[0] if rgb else None),('run01_last_raw.png',rgb[-1] if rgb else None),
                     ('run01_last_color_reference_debug.png',dbg[-1] if dbg else None)]:
        if row:
            p=Path(row['path']);shutil.copyfile(p,public/name);images.append({'public':name,'source':str(p),'sha256':sha(p)})
report['original_entry_results'] = [
 {'run':1,'returncode':143,'elapsed_s':113.126067,'guard':'GS_USB_ECHO_ID_ERROR','close_or_lift':False},
 {'run':2,'returncode':143,'elapsed_s':137.914837,'guard':'CAN_RX_STALLED_3S','close_or_lift':False},
 {'run':3,'returncode':1,'elapsed_s':420.758947,'guard':None,'close_or_lift':False,
  'all_fine_waypoints_reached':66,'fine_motion_limit':134,
  'fault':'FAULT_AUTOMATIC_RGB_CAPTURE_UNCONFIRMED_NO_CLOSE',
  'specific_short_circuit_subcheck':'unknown: grasper diagnostic topic was not recorded',
  'entry_script_end':'observe completion wait timeout; actual controller had continued through SEARCH/ALIGN/GRASP_READY and approach',
  'operator_TERM_sent':False}]
for run in (2,3):
    idx=root/('run%02d_capture/frames.jsonl'%run)
    rows=[json.loads(s) for s in idx.read_text().splitlines() if s.strip()]
    report['run%02d_states'%run]=[s for s in rows if s.get('kind')=='state']
    rgb=[s for s in rows if s.get('kind')=='rgb']
    dbg=[s for s in rows if s.get('kind')=='raw_color_debug']
    report['run%02d_rgb_count'%run]=len(rgb)
    report['run%02d_last_rgb_row'%run]=rgb[-1] if rgb else None
    for kind,pool in [('last_raw',rgb),('last_color_reference_debug',dbg)]:
        if pool:
            p=Path(pool[-1]['path']);name='run%02d_%s.png'%(run,kind)
            shutil.copyfile(p,public/name)
            images.append({'public':name,'source':str(p),'sha256':sha(p)})
report['run03_recorder_end']='natural 600-second duration budget; not manually signalled'
report['original_images']=images
members=[];omitted=[]
with tarfile.open(public/'runtime_originals.tar.gz','w:gz') as tf:
    for p in sorted(root.rglob('*')):
        if not p.is_file() or p.suffix not in ['.json','.jsonl','.log','.py','.xml','.yaml','.sh'] or 'rollback' in p.parts:continue
        if p.stat().st_size>2_000_000:
            omitted.append({'path':str(p),'bytes':p.stat().st_size,'sha256':sha(p),'private_retained':True});continue
        blob=p.read_bytes(); name=str(p.relative_to(root))
        info=tarfile.TarInfo(name);info.size=len(blob);info.mode=0o644
        tf.addfile(info,io.BytesIO(blob))
        members.append({'path':name,'bytes':len(blob),'sha256':hashlib.sha256(blob).hexdigest()})
with tarfile.open(public/'runtime_originals.tar.gz') as tf:
    for r in members:assert hashlib.sha256(tf.extractfile(r['path']).read()).hexdigest()==r['sha256']
report['archive_members']=members;report['large_streams_private']=omitted
(public/'assessment.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
manifest=[{'path':str(p.relative_to(public)),'bytes':p.stat().st_size,'sha256':sha(p)} for p in sorted(public.iterdir()) if p.is_file() and p.name!='manifest.json']
(public/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'phase':phase,'archive_members_verified':len(members),'public_files':len(manifest),'images':len(images),'large_streams_private':len(omitted),'states':report.get('run01_states',[])[-3:]}))
