import unittest
import cv2
import numpy as np
from cup_silhouette_geometry import fit_silhouette,model_outline,sample_outline


class UprightModel(unittest.TestCase):
    def test_synthetic_metric_recovery(self):
        origin=np.array([0.,-.5,.4]);target=np.array([.03,0.,.10])
        forward=target-origin;forward/=np.linalg.norm(forward)
        right=np.cross(forward,[0,0,1]);right/=np.linalg.norm(right)
        down=np.cross(forward,right);rotation=np.column_stack((right,down,forward))
        k=np.array([[260.,0,160],[0,260,120],[0,0,1]])
        truth=[.03,0,.025,.040];plane=[0,0,0];d=np.zeros(5)
        outline=model_outline(truth,.2,plane,rotation,origin,k,d)
        mask=np.zeros((240,320),dtype=np.uint8)
        cv2.fillConvexPoly(mask,np.round(outline).astype(int),1)
        rng=np.random.default_rng(7);angle=rng.uniform(0,2*np.pi,500);radius=.035*np.sqrt(rng.uniform(0,1,500))
        upper=np.column_stack((.03+radius*np.cos(angle),radius*np.sin(angle),np.full(500,.2)))
        result=fit_silhouette(mask,upper,plane,rotation,origin,k,d)
        self.assertGreater(result['mask_iou'],.94)
        self.assertAlmostEqual(result['height_m'],.2,places=5)
        self.assertAlmostEqual(result['nominal_grasp_center_base_m'][0],.03,delta=.004)
        self.assertAlmostEqual(result['upper_diameter_m'],.080,delta=.006)

    def test_empty_inputs_rejected(self):
        with self.assertRaises(ValueError):
            fit_silhouette(np.zeros((10,10),dtype=np.uint8),np.zeros((10,3)),[0,0,0],np.eye(3),np.zeros(3),np.eye(3),np.zeros(5))

    def test_two_distinct_views_share_one_metric_model(self):
        target=np.array([.03,0.,.10]);k=np.array([[260.,0,160],[0,260,120],[0,0,1]])
        def view(origin):
            forward=target-origin;forward/=np.linalg.norm(forward)
            right=np.cross(forward,[0,0,1]);right/=np.linalg.norm(right)
            rotation=np.column_stack((right,np.cross(forward,right),forward))
            outline=model_outline([.03,0,.025,.04],.2,[0,0,0],rotation,origin,k,np.zeros(5))
            mask=np.zeros((240,320),dtype=np.uint8);cv2.fillConvexPoly(mask,np.round(outline).astype(int),1)
            return dict(mask=mask,rotation=rotation,origin=origin,k=k,d=np.zeros(5))
        first=view(np.array([0.,-.5,.4]));second=view(np.array([.3,-.4,.45]))
        angles=np.linspace(0,2*np.pi,300)
        upper=np.column_stack((.03+.03*np.cos(angles),.03*np.sin(angles),np.full(300,.2)))
        result=fit_silhouette(first['mask'],upper,[0,0,0],first['rotation'],first['origin'],k,np.zeros(5),[second])
        self.assertEqual(result['fitted_view_count'],2)
        self.assertAlmostEqual(result['nominal_grasp_center_base_m'][0],.03,delta=.004)

    def test_bad_outline_rejected(self):
        with self.assertRaises(ValueError):sample_outline([[0,0],[0,0],[0,0]])


if __name__=='__main__':unittest.main()
