"""Selected immutable evidence + verified hashes, no device/control operation."""
from pathlib import Path
import collections,hashlib,io,json,shutil,sys,tarfile
root=Path(__file__).resolve().parent
public=Path('/mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint32_partial_view_early_capture')
phase=sys.argv[1]
sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
report={'phase':phase,'rollback':'2cbd96c','private_root':str(root),
 'approval':'同意局部修改并实测（同一方块部分裁切继续纠偏、原夹持通过即可提前结束靠近）','final_capture_reference_uv':[.5375,.825],
 'formal_calibration_accepted':False,'confirmed_new_automatic_grasp':False,
 'diagnostic_total_elapsed_s':None,'speedup_claim':False}
for name in ['check_scope.json','deployment_verified.json','deployment_retry01.json','command_results.json','current_sdk.json','pre_entry_sdk.json','recovered_sdk.json','final_sdk.json','run_result.json']:
    p=root/name
    if p.exists():
        d=json.loads(p.read_text())
        if name.endswith('sdk.json'):
            fresh=[s for s in d['samples'] if s['fresh_after_passive_connection']]
            d={'error':d['error'],'quality':d['quality'],'last':fresh[-1] if fresh else None}
        report[name]=d
for name in ['check_scope.py','check_scope.json','prepare_original_entry.py','capture_repeat_frames.py','package_checkpoint32.py','analyze_run.py','run_result.json']:
    p=root/name
    if p.exists():shutil.copyfile(p,public/name)
indices=sorted(root.glob('capture*/frames.jsonl'))
images=[]
if indices:
    rows=[json.loads(s) for idx in indices for s in idx.read_text().splitlines() if s.strip()]
    report['row_counts']=dict(collections.Counter(s['kind'] for s in rows))
    report['states']=[s for s in rows if s['kind']=='state']
    diag=[s for s in rows if s['kind']=='grasp_diagnostic']
    report['grasp_diagnostic_counts']=dict(collections.Counter(s['diagnostic'] for s in diag))
    report['last_grasp_diagnostics']=diag[-12:]
    rgb=[s for s in rows if s['kind']=='rgb']
    report['last_rgb_row']=rgb[-1] if rgb else None
    chosen={}
    if rgb:chosen.update(first_raw=rgb[0],last_raw=rgb[-1])
    for state in ['AUTOMATIC_RGB_PREGRASP','AUTOMATIC_RGB_DESCENT','AUTOMATIC_RGB_CAPTURE_CORRECTION']:
        pool=[s for s in rgb if s.get('state')==state]
        if pool:chosen[state.lower()+'_first']=pool[0];chosen[state.lower()+'_last']=pool[-1]
    debug=[s for s in rows if s['kind']=='raw_color_debug']
    if debug:chosen['last_raw_color_debug']=debug[-1]
    for name,row in chosen.items():
        p=Path(row['path']);target=public/(name+'.png');shutil.copyfile(p,target)
        images.append({'public':target.name,'source':str(p),'sha256':sha(p),'metadata':row})
        if name in ['first_raw','last_raw'] and row.get('depth_path'):
            p=Path(row['depth_path']);target=public/(name+'_depth_raw.png');shutil.copyfile(p,target)
            images.append({'public':target.name,'source':str(p),'sha256':sha(p),
                           'depth_stamp_ns':row['depth_stamp_ns'],'paired_rgb_stamp_ns':row['stamp_ns'],
                           'note':'unmodified raw depth, not depth registered to colour'})
report['images']=images
members=[];large=[]
with tarfile.open(public/'runtime_originals.tar.gz','w:gz') as tf:
    for p in sorted(root.rglob('*')):
        if not p.is_file() or p.suffix not in ['.py','.json','.jsonl','.log','.xml']:continue
        if p.stat().st_size>2_000_000:
            large.append({'path':str(p),'bytes':p.stat().st_size,'sha256':sha(p),'retained_private':True});continue
        data=p.read_bytes();name=str(p.relative_to(root));info=tarfile.TarInfo(name)
        info.size=len(data);info.mode=0o644;tf.addfile(info,io.BytesIO(data))
        members.append({'path':name,'bytes':len(data),'sha256':hashlib.sha256(data).hexdigest()})
with tarfile.open(public/'runtime_originals.tar.gz') as tf:
    for r in members:assert hashlib.sha256(tf.extractfile(r['path']).read()).hexdigest()==r['sha256']
report['archive_members']=members;report['large_private_streams']=large
(public/'assessment.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
manifest=[{'path':p.name,'bytes':p.stat().st_size,'sha256':sha(p)} for p in sorted(public.iterdir()) if p.is_file() and p.name!='manifest.json']
(public/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'phase':phase,'archive_verified':len(members),'images':len(images),'large_private_streams':len(large),'last_states':report.get('states',[])[-3:]}))
