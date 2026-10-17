"""Reproduce checkpoint32 facts from retained logs; no ROS or device access."""
from pathlib import Path
import collections,json,re
root=Path(__file__).resolve().parent
def rows(path):
    with path.open() as stream:
        for line in stream:
            try:yield json.loads(line)
            except json.JSONDecodeError:continue  # A live final line is not treated as evidence.
def analyze(run, capture):
    log=(root/run/'visual_stack.log').read_text().splitlines()
    reached=[]; steps=[]; views=[]
    for line in log:
        m=re.search(r'AUTOMATIC_RGB_WAYPOINT_REACHED waypoint=(\d+)/(\d+)',line)
        if m:reached.append([int(v) for v in m.groups()])
        m=re.search(r'AUTOMATIC_RGB_STEP=(\d+) waypoint=(\d+)/(\d+) correction=([\d.]+)',line)
        if m:steps.append(dict(cycle=int(m[1]),cursor=int(m[2]),total=int(m[3]),correction_m=float(m[4])))
        if 'RGB_VIEW image_stamp=' in line:views.append(line)
    counts=collections.Counter(); diagnostics=collections.Counter(); latest={}; states=[]
    observations=[]
    for row in rows(root/capture/'frames.jsonl'):
        counts[row['kind']]+=1
        if row['kind'] in ('rgb','raw_color_debug','state','grasp_diagnostic'):latest[row['kind']]=row
        if row['kind']=='state':states.append(row)
        if row['kind']=='grasp_diagnostic':diagnostics[row['diagnostic']]+=1
        if row['kind']=='rgbd_observation':observations.append(row)
    return dict(run=run,capture=capture,completed_waypoint_count=len(reached),
        reached_zero_based_indices=reached,steps=steps,last_views=views[-5:],
        partial_view_true_count=sum('partial_view=true' in v for v in views),
        partial_view_false_count=sum('partial_view=false' in v for v in views),
        early_capture_pass_count=sum('EARLY_CAPTURE_CONFIRMED' in s for s in log),
        milestones=[s for s in log if 'STATE ->' in s or 'Grasp sequence stopped:' in s],
        last_motion_budget=[s for s in log if 'MOTION_BUDGET commands=' in s][-1:],
        last_exact_TF_failure=[s for s in log if 'NEAR_RGB_EXACT_TF_FAILED' in s][-1:],
        rgb_mismatch_log_count=sum('NEAR_RGB_REJECTED:LOCKED_TARGET_RGB_MISMATCH' in s for s in log),
        final_threeD_jaw_rows=[s for s in log if 'JAW_CAPTURE mode=' in s],
        can_guard=(root/run/'can_health.log').read_text(),counts=dict(counts),
        diagnostics=dict(diagnostics),latest=latest,states=states,
        last_observation=observations[-1] if observations else None)
result=dict(source_commit='1708e7f',rollback='2cbd96c',
    runs=[analyze('original_run01','capture'),analyze('original_run02','capture_retry01')],
    original_entry01_returncode=143,original_entry02_returncode=143,
    both_stops='original CAN guardian; not agent TERM or wrapper deadlines',
    new_close_or_lift=False,full_automatic_grasp_acceptance_proved=False,
    partial_view_hardware_branch_exercised=False,partial_view_actual_method_test_passed=True,
    early_capture_checks_ran_but_never_passed=True,
    mismatch_interpretation='Original final association returns before pixel/3D jaw checks; adjacent 56-57mm RGB correction estimates are not the exact rejection-frame residual or object displacement.',
    final_sdk_quality=json.loads((root/'final_sdk.json').read_text())['quality'],
    last_known_q_not_current=[.201286316,2.199758176,-.956070752,1.188215504,-1.045401476,-.111693932],
    actual_current_pose_enable_gripper_unknown_without_fresh_feedback=True,
    production_scope_for_new_association_change_approved=False,
    diagnostic_total_elapsed_s=None,speedup_claim=False)
(root/'run_result.json').write_text(json.dumps(result,indent=2,ensure_ascii=False)+'\n')
print(json.dumps({'runs':[{'run':r['run'],'reached':r['completed_waypoint_count'],
 'partial_view_true':r['partial_view_true_count'],'early_capture_pass':r['early_capture_pass_count'],
 'jaw_geometry_rows':len(r['final_threeD_jaw_rows']),'guard':r['can_guard'].strip()} for r in result['runs']],
 'fresh_final':result['final_sdk_quality']['fresh_samples']},ensure_ascii=False))
