"""Package small reproducible facts, not binaries/build products or giant streams."""
from pathlib import Path
import hashlib,io,json,shutil,sys,tarfile
root=Path(__file__).resolve().parent
public=Path('/mnt/hgfs/ub/docs/evidence/piper_calibration_resume_20261017/checkpoint33_association_can_rootcause')
phase=sys.argv[1];sha=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
report=dict(phase=phase,rollback='70d6d12',private_root=str(root),
            full_automatic_goal_achieved=False,diagnostic_total_elapsed_s=None,speedup_claim=False)
for name in ['offline_results.json','check_scope.json','old_stall_analysis.json',
 'passive_baseline_start.json','passive_baseline_result.json','usb_device_reset_result.json',
 'after_reset_baseline_start.json','after_reset_baseline_result.json','firmware_query_result.json',
 'endpoint_status.json','run_result.json','current_sdk.json','final_sdk.json']:
 p=root/name
 if p.exists():report[name]=json.loads(p.read_text())
for name in ['observe_usb_can.py','observe_usb_can_v1.py','reset_only_usb_can.py',
 'analyze_old_stalls.py','check_scope.py','check_scope.json','package_checkpoint33.py']:
 p=root/name
 if p.exists():shutil.copyfile(p,public/name)
members=[];large=[]
with tarfile.open(public/'runtime_originals.tar.gz','w:gz') as out:
 for p in sorted(root.rglob('*')):
  if not p.is_file() or p.suffix not in ['.py','.json','.jsonl','.log','.xml']:continue
  if p.stat().st_size>2_000_000:
   large.append(dict(path=str(p),bytes=p.stat().st_size,sha256=sha(p),retained_private=True));continue
  data=p.read_bytes();name=str(p.relative_to(root));info=tarfile.TarInfo(name);info.size=len(data);info.mode=0o644
  out.addfile(info,io.BytesIO(data));members.append(dict(path=name,bytes=len(data),sha256=hashlib.sha256(data).hexdigest()))
with tarfile.open(public/'runtime_originals.tar.gz') as inp:
 for r in members:assert hashlib.sha256(inp.extractfile(r['path']).read()).hexdigest()==r['sha256']
report.update(archive_members=members,large_private_files=large)
(public/'assessment.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
manifest=[dict(path=p.name,bytes=p.stat().st_size,sha256=sha(p)) for p in sorted(public.iterdir()) if p.is_file() and p.name!='manifest.json']
(public/'manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps(dict(phase=phase,archive_verified=len(members),public_files=len(manifest),private_large=len(large))))
