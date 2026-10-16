"""Offline provenance for an unpaired A; no device, ROS node or fitting calls."""
import hashlib,json,sys,time,xml.etree.ElementTree as ET
from pathlib import Path
import numpy as np

REPO=Path('/mnt/hgfs/ub')
TESTS=REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'
sys.path.insert(0,str(TESTS))
from export_calibration_bundle import verify_bundle,load_installed_model,base_tool_fk
from fit_paired_calibration import check_pairs,transform

def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def save(p,v):
    with p.open('x') as f:json.dump(v,f,indent=2,allow_nan=False)

def main(out):
    if out.exists():raise FileExistsError('Never overwrite prior analysis')
    started=time.time()
    base=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint01'
    bundle=base/'portable_good20'
    manifest=json.loads((bundle/'manifest.json').read_text());verify_bundle(bundle,manifest)
    rows=[json.loads(line) for line in (bundle/'capture/observer.jsonl').read_text().splitlines()]
    quality=json.loads((base/'quality_all60/report.json').read_text())
    frames={f['snapshot']:f for f in quality['frames']}
    calib=json.loads((bundle/'calibration.json').read_text())
    factory=calib['depth_to_color']
    assert factory['source_frame']=='camera_depth_optical_frame'
    assert factory['target_frame']=='camera_color_optical_frame'
    rotation=np.array(factory['R_row_major']).reshape(3,3)
    translation=np.array(factory['t_m'])
    urdf,task_path=load_installed_model();model=ET.fromstring(urdf)
    sdk=json.loads((bundle/'sdk_review.json').read_text())
    source_inputs=[base/'A_assessment.json',base/'quality_all60/report.json',bundle/'manifest.json',
        bundle/'calibration.json',bundle/'sdk_review.json',bundle/'capture/observer.jsonl',
        TESTS/'fit_paired_calibration.py',TESTS/'export_calibration_bundle.py',Path(task_path)]
    point_rows=[]
    for row in rows:
        frame=frames[row['snapshot']]
        assert frame['good_top_frame']
        assert np.array_equal(row['q_rad'],frame['actual_q_rad'])
        depth=np.array(frame['cube_center_depth_candidate_m'])
        color=np.array(frame['cube_center_color_candidate_m'])
        assert depth.shape==color.shape==(3,) and np.isfinite([depth,color]).all()
        fk=transform(base_tool_fk(model,row['q_rad']))
        matches=[s for s in sdk['samples'] if s['feedback_fresh'] and s['q_driver_rad']==row['q_rad']]
        assert matches,'No archived same-q FK witness'
        fk_delta=max(float(np.max(np.abs(fk-np.array(s['T_base_tool'])))) for s in matches)
        point_rows.append({'snapshot':row['snapshot'],'stamps_ns':row['stamps_ns'],
            'q_driver_rad':row['q_rad'],'T_base_tool_observe_from_actual_q':fk.tolist(),
            'camera_center_depth_candidate_m':depth.tolist(),
            'camera_center_color_candidate_m':color.tolist(),
            'D_to_C_forward_difference_m':float(np.linalg.norm(rotation@depth+translation-color)),
            'C_to_D_inverse_difference_m':float(np.linalg.norm(np.linalg.solve(rotation,color-translation)-depth)),
            'same_q_archived_FK_max_component_difference':fk_delta,
            'archived_FK_is_arithmetic_witness_not_a_time_synchronized_measurement':True,
            'B_present':False,'T_base_tool_grip':None})
    document={'schema_version':1,'frames':{'base':'base_link','tool':'gripper_base','camera':'camera_depth_optical_frame'},
        'pairs':[{'pair_id':'new_pair03_replacement_A_candidate_20261017','role':'fit',
            'reference':'cube_geometric_center','camera_center_verified':False,'physical_grip_verified':False,
            'released_without_object_motion_verified':False,
            'camera_center_m':point_rows[0]['camera_center_depth_candidate_m'],
            'T_base_tool_observe':point_rows[0]['T_base_tool_observe_from_actual_q'],'T_base_tool_grip':None}]}
    try:
        check_pairs(document)
    except ValueError as error:rejection=str(error)
    else:raise AssertionError('Unpaired candidate was incorrectly accepted')
    maximum_forward=max(p['D_to_C_forward_difference_m'] for p in point_rows)
    maximum_inverse=max(p['C_to_D_inverse_difference_m'] for p in point_rows)
    maximum_fk=max(p['same_q_archived_FK_max_component_difference'] for p in point_rows)
    assert maximum_forward<1e-12 and maximum_inverse<1e-12 and maximum_fk<1e-12
    report={'offline_only':True,'previous_goal_turn_classification':'progress: completed qualified newA and exact rollback in f549f38',
        'question':'Bind the new20 unchanged A frames to both optical frames and actual-q FK without inventing B or fitting.',
        'parent_commit':'f549f38','selected_A_frames':len(point_rows),'source_sha256':{str(p):sha(p) for p in source_inputs},
        'factory_D_to_C':factory,'factory_rotation_orthogonality_max_abs':float(np.max(np.abs(rotation.T@rotation-np.eye(3)))),
        'factory_rotation_determinant':float(np.linalg.det(rotation)),
        'factory_rotation_not_silently_orthogonalized':True,
        'maximum_forward_difference_m':maximum_forward,'maximum_inverse_difference_m':maximum_inverse,
        'maximum_same_q_archived_FK_component_difference':maximum_fk,
        'generated_model_sha256':hashlib.sha256(urdf.encode()).hexdigest(),
        'fitter_existing_frame_contract':'camera_depth_optical_frame; use saved depth center exactly once. A future color-contract change requires approval.',
        'unpaired_input_rejected_by_existing_check_pairs':rejection,
        'missing_B':{'T_base_tool_grip':None,'physical_contact_confirmed':None,'same_point_unchanged_confirmed':None},
        'production_modified':False,'fitting_performed':False,'heldout_used':False,
        'hardware_or_ROS_node_started':False,'absolute_accuracy_verified':False,
        'remaining_training_ids':['new_pair03','new_pair04','new_pair05','new_pair06'],
        'next_required_external_state':'User at site for supported same-point B capture, preserving newA cube/board position.',
        'elapsed_s':time.time()-started,'points':point_rows}
    out.mkdir(parents=True)
    save(out/'report.json',report);save(out/'unpaired_input_rejection_fixture.json',document)
    (out/'robot_description_used.urdf').write_text(urdf)
    print(json.dumps({k:report[k] for k in ['selected_A_frames','maximum_forward_difference_m','maximum_inverse_difference_m','maximum_same_q_archived_FK_component_difference','unpaired_input_rejected_by_existing_check_pairs','elapsed_s']}))

if __name__=='__main__':main(Path(sys.argv[1]))
