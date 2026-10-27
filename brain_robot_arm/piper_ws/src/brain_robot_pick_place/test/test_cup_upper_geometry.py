import unittest
import numpy as np
from estimate_cup_upper_geometry import table_plane, upper_circle, transform_matrix


class GeometryCandidates(unittest.TestCase):
    def test_plane_with_outliers(self):
        rng=np.random.default_rng(3)
        xy=rng.uniform(-.3,.3,(1000,2))
        points=np.column_stack((xy,.01*xy[:,0]+.002+rng.normal(0,.0002,1000)))
        points=np.vstack((points,rng.uniform(-.3,.3,(150,3))))
        r=table_plane(points)
        self.assertAlmostEqual(r['z_equals_ax_by_c'][2],.002,places=3)
        self.assertGreater(r['support'],900)

    def test_observed_disk_boundary_not_entire_filled_disk(self):
        rng=np.random.default_rng(4)
        angle=rng.uniform(0,2*np.pi,6000);radius=.035*np.sqrt(rng.uniform(0,1,6000))
        cloud=np.column_stack((.3+radius*np.cos(angle),.05+radius*np.sin(angle),np.full(6000,.2)))
        r=upper_circle(cloud)
        self.assertAlmostEqual(r['diameter_m'],.070,delta=.003)
        self.assertLess(r['observed_boundary_points'],len(cloud))

    def test_missing_data_rejected(self):
        for f in (table_plane,upper_circle):
            with self.assertRaises(ValueError):f(np.zeros((10,3)))

    def test_invalid_quaternion_rejected(self):
        with self.assertRaises(ValueError):transform_matrix(dict(quaternion_xyzw=[0,0,0,0],translation=[0,0,0]))


if __name__=='__main__':unittest.main()
