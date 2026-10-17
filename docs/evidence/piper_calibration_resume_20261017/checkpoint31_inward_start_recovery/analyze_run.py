"""Fixed runtime evidence only; no ROS, CAN or physical commands."""
from pathlib import Path
import collections,json,re
root=Path(__file__).resolve().parent
log=(root/'original_run01/visual_stack.log').read_text()
rows=[json.loads(s) for s in (root/'capture/frames.jsonl').read_text().splitlines() if s.strip()]
trajectories=[s for s in rows if s['kind']=='arm_trajectory']
reached=[int(v) for v in re.findall(r'AUTOMATIC_RGB_WAYPOINT_REACHED waypoint=(\d+)/70',log)]
assert reached==list(range(64)),reached
steps=[]
for line in log.splitlines():
    m=re.search(r'AUTOMATIC_RGB_STEP=(\d+) waypoint=(\d+)/(\d+) correction=([\d.]+)',line)
    if m:steps.append({'cycle':int(m[1]),'cursor':int(m[2]),'count':int(m[3]),'correction_m':float(m[4])})
    m=re.search(r'RGB_VIEW image_stamp=(\d+) box=\(([^)]+)\) gaze=(\w+) recovery=(\w+)',line)
    if m and steps:steps[-1].update(image_stamp_ns=int(m[1]),box=[float(v) for v in m[2].split(',')],gaze=m[3],recovery=m[4])
last=[s for s in steps if s['cursor']==64]
assert len(last)==54 and sum(s['recovery']=='true' for s in last)==51
inward=[s for s in trajectories if len(s['points'])>2 and
        s['points'][0]['positions'][3]<-.8 and -.8<=s['points'][-1]['positions'][3]<=1.2]
assert inward
observe=inward[0];j4=[s['positions'][3] for s in observe['points']]
assert len(j4)==16 and all(b>=a for a,b in zip(j4,j4[1:]))
assert 'REAL ARM trajectory accepted: 16 points' in log
assert 'STATE -> SEARCH (OBSERVE_POSE_REACHED)' in log
sdk=json.loads((root/'final_sdk.json').read_text());fresh=[s for s in sdk['samples'] if s['fresh_after_passive_connection']]
assert fresh and all(fresh[-1]['enabled']) and fresh[-1]['gripper_mm']==99.6
out={'scope':'inward-start fix offline+original-entry trial, not a full grasp success',
 'source_commit':'5dd85aa','rollback':'e0dc6de',
 'actual_observe_recovery':{'published_trajectory':observe,'j4_rad':j4,
 'adapter_accepted_16_point_plan':True,'real_observe_reached_event':True},
 'unexecuted_or_initial_hold_messages_not_counted_as_recovery':True,
 'fine_waypoints_reached':64,'fine_waypoint_count':70,'last_reached_zero_based_index':63,
 'stopped_cursor':64,'commands_at_stopped_cursor':54,
 'recovery_mode_commands_at_stopped_cursor':51,'last12_steps':last[-12:],
 'last_reference_uv':[.534783,.801449],
 'post_waypoint_capture_continuation_reached':False,
 'motion_budget_log':re.findall(r'AUTOMATIC_RGB_MOTION_BUDGET[^\n]+',log)[-1],
 'fault':'FAULT_AUTOMATIC_RGB_CHECKED_MOTION_BUDGET_EXHAUSTED_NO_CLOSE',
 'interpretation':'Observed repeated clipped-view recovery at the same descent waypoint; no unique geometry/root-cause proof or new production fix claimed',
 'new_close_or_lift':False,'guardian_log_bytes':(root/'original_run01/can_health.log').stat().st_size,
 'final_feedback':fresh[-1],'final_sdk_quality':sdk['quality'],
 'all_owned_sources_exited_verified':True,
 'entry_stop':'TERM only verified main121159 after recorded FAULT, original enable-hold cleanup',
 'recorder_stop':'SIGINT only own recorder121077 after physical sources exited; not duration/size end',
 'next_production_scope_approved':False,'formal_calibration_accepted':False,
 'full_automatic_grasp_acceptance_proved':False,'diagnostic_total_elapsed_s':None,'speedup_claim':False}
(root/'run_result.json').write_text(json.dumps(out,indent=2,ensure_ascii=False)+'\n')
print(json.dumps({k:out[k] for k in ['fine_waypoints_reached','fine_waypoint_count','commands_at_stopped_cursor','recovery_mode_commands_at_stopped_cursor','fault','new_close_or_lift']}))
