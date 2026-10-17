"""Finite read-only retrospective; TX absence is explicitly inconclusive."""
from pathlib import Path
import collections,json,re,subprocess,time
root=Path(__file__).resolve().parent
prior=Path('/home/johnwick/brain_robot_logs/partial_capture_20261017.NQgLqF')
report={'scope':'old retained candump windows, not complete TX evidence',
        'sdk_local_loopback':False,'missing_TX_does_not_prove_no_command':True,'runs':[]}
for run in ('original_run01','original_run02'):
    ids=collections.Counter();last_ids={};first=last=None;control=[]
    for line in (prior/run/'gripper_can.log').open():
        m=re.match(r'\(([\d.]+)\)\s+can0\s+([0-9A-Fa-f]+)#([0-9A-Fa-f]*)',line)
        if not m:continue
        stamp=float(m[1]);cid=int(m[2],16);first=stamp if first is None else first;last=stamp
        ids[hex(cid)]+=1;last_ids[hex(cid)]=stamp
        if 0x150<=cid<=0x159 or cid in (0x470,0x471,0x472):control.append([stamp,hex(cid),m[3]])
    report['runs'].append(dict(run=run,retained_first_epoch=first,retained_last_epoch=last,
      IDs=dict(ids),last_recorded_RX_ID_epoch=last_ids,recorded_control_frames=control[-20:],
      zero_filled_0x1C_frames_are_feedback_not_TX=True,
      note='Window/flush completeness is not assumed; last candump timestamp is not exact physical stop.'))
boot=time.time()-float(Path('/proc/uptime').read_text().split()[0])
kernel=subprocess.check_output(['sudo','-n','dmesg','--color=never'],text=True)
report['recent_kernel_events']=[]
for line in kernel.splitlines():
    m=re.match(r'\[\s*([\d.]+)\]',line)
    if m and any(s in line for s in ('gs_usb','TRB DMA ptr')) and boot+float(m[1])>1792224000:
        report['recent_kernel_events'].append(dict(estimated_epoch=boot+float(m[1]),line=line))
(root/'old_stall_analysis.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps({'runs':[dict(run=r['run'],first=r['retained_first_epoch'],last=r['retained_last_epoch'],
 control_frames_captured=len(r['recorded_control_frames'])) for r in report['runs']],
 'recent_kernel_events':report['recent_kernel_events'],'absence_of_TX_inconclusive':True}))
