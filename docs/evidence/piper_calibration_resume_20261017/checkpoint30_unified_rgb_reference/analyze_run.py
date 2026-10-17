"""Read-only fixed-log analysis of this attempt; not a controller."""
from pathlib import Path
import collections,json,math,re
root=Path(__file__).resolve().parent
log=(root/'original_run01/visual_stack.log').read_text()
rows=[json.loads(s) for s in (root/'capture/frames.jsonl').read_text().splitlines() if s.strip()]
di=[s for s in rows if s['kind']=='grasp_diagnostic']
rejections=[s for s in di if 'point 0 joint4=' in s['diagnostic']]
reached=[int(s) for s in re.findall(r'AUTOMATIC_RGB_WAYPOINT_REACHED waypoint=(\d+)/72',log)]
assert reached==list(range(54)),reached
refs=re.findall(r'RGB_APPROACH_REFERENCE uv=\(([^)]+)\) capture_phase=(\w+)',log)
assert refs and refs[-1]==('0.528521,0.747183','false')
assert len(rejections)==6
sdk=json.loads((root/'final_sdk.json').read_text())
fresh=[s for s in sdk['samples'] if s['fresh_after_passive_connection']]
last=fresh[-1]
assert all(last['enabled']) and last['gripper_mm']==99.6
q4=last['q_driver_rad'][3]
assert abs(q4-(-.800226056))<1e-12
report={'source':'fixed original_run01 log + received diagnostic messages + passive final SDK',
 'states_verified_in_controller_log':['OBSERVE_POSE_REACHED','SEARCH','ALIGN','GRASP_READY'],
 'fine_waypoints_reached':len(reached),'fine_waypoint_count':72,'last_zero_based_waypoint':53,
 'last_reference_uv':[float(s) for s in refs[-1][0].split(',')],
 'terminal_capture_continuation_reached':False,
 'last_requested_joint4_endpoint_rad':-.8,'actual_joint4_rad':q4,
 'actual_below_task_min_rad':-.8-q4,'actual_below_task_min_deg':math.degrees(-.8-q4),
 'point0_joint4_diagnostic_rejection_count':len(rejections),'received_rejections':rejections,
 'rejection_explanation':'Several full-planned candidates stopped at their measured first point; some other candidates had incomplete Cartesian paths. No claim all suffix points were in bounds.',
 'fault':'FAULT_AUTOMATIC_RGB_STEP_EXECUTION_FAILED','new_close_or_lift':False,
 'guardian_log_bytes':(root/'original_run01/can_health.log').stat().st_size,
 'last_motion_budget_log':re.findall(r'AUTOMATIC_RGB_MOTION_BUDGET[^\n]+',log)[-1],
 'final_feedback':last,'final_sdk_quality':sdk['quality'],
 'all_owned_sources_exited_verified_by_process_check':True,
 'entry_stop':'operator-agent TERM after recorded FAULT, original enable-hold cleanup',
 'recorder_stop':'own recorder SIGINT after physical sources exited; not duration/size budget',
 'diagnostic_total_elapsed_s':None,'speedup_claim':False,
 'next_unapproved_scope':'inward-only takeover from tiny measured start-bound deviation; no production change made'}
(root/'run_result.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
print(json.dumps({k:report[k] for k in ['fine_waypoints_reached','last_reference_uv','terminal_capture_continuation_reached','actual_below_task_min_deg','point0_joint4_diagnostic_rejection_count','fault','new_close_or_lift']}))
