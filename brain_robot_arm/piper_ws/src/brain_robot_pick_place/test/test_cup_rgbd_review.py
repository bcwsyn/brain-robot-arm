import unittest
import math
import numpy as np
from review_cup_rgbd import depth_statistics, region_statistics


class SurfaceSummary(unittest.TestCase):
    def test_missing_is_not_zero_distance(self):
        row=depth_statistics([0,math.nan,math.inf,-1])
        self.assertEqual(row['count'],0)
        self.assertIsNone(row['median_surface_z_m'])

    def test_surface_summary_preserves_distribution(self):
        row=depth_statistics([.2,.3,.4,0,math.nan])
        self.assertEqual(row['count'],3)
        self.assertAlmostEqual(row['median_surface_z_m'],.3)
        self.assertAlmostEqual(row['p10_p90_m'][0],.22)
        self.assertAlmostEqual(row['p10_p90_m'][1],.38)

    def test_projected_duplicates_do_not_inflate_rgb_support(self):
        uv=np.array([[[1.,1.],[1.,1.],[9.,9.]]])
        pixels=uv.astype(int)
        valid=np.ones((1,3),dtype=bool)
        r=region_statistics(uv,pixels,valid,np.array([[.2,.2,.9]]),[0,0,3,3])
        self.assertEqual(r['count'],2)
        self.assertEqual(r['unique_projected_rgb_pixels'],1)

    def test_empty_band_is_unknown_surface_depth(self):
        uv=np.zeros((1,1,2));valid=np.zeros((1,1),dtype=bool)
        r=region_statistics(uv,uv.astype(int),valid,np.zeros((1,1)),[0,0,3,3])
        self.assertEqual(r['unique_projected_rgb_pixels'],0)
        self.assertIsNone(r['median_surface_z_m'])


if __name__=='__main__':unittest.main()
