"""Metric upright frustum candidate from RGB silhouette, table and top depth.

This is an offline hypothesis, not a robot command or proof of cup retention.
"""
import cv2
import numpy as np
from scipy.optimize import least_squares


def sample_outline(polygon, count=64):
    p=np.asarray(polygon,dtype=float).reshape(-1,2)
    ends=np.roll(p,-1,axis=0);length=np.linalg.norm(ends-p,axis=1)
    total=float(length.sum())
    if len(p)<3 or total<1e-6:
        raise ValueError('Degenerate silhouette')
    cumulative=np.r_[0,np.cumsum(length)]
    locations=np.linspace(0,total,count,endpoint=False)
    indices=np.minimum(np.searchsorted(cumulative,locations,side='right')-1,len(p)-1)
    weight=(locations-cumulative[indices])/np.maximum(length[indices],1e-12)
    return p[indices]+(ends-p)[indices]*weight[:,None]


def model_outline(parameters,height,plane,rotation_base_color,origin_base_color,k,d):
    x,y,rb,rt=parameters
    a,b,c=plane
    normal=np.array([-a,-b,1.]);normal/=np.linalg.norm(normal)
    first=np.array([1.,0,a]);first/=np.linalg.norm(first)
    second=np.cross(normal,first)
    foot=np.array([x,y,a*x+b*y+c])
    angles=np.linspace(0,2*np.pi,96,endpoint=False)
    radial=np.cos(angles)[:,None]*first+np.sin(angles)[:,None]*second
    points=np.vstack((foot+rb*radial,foot+height*normal+rt*radial))
    camera=(points-origin_base_color)@rotation_base_color
    if np.min(camera[:,2])<=.01:
        raise ValueError('Candidate behind camera')
    pixels,_=cv2.projectPoints(camera,np.zeros(3),np.zeros(3),k,d)
    return cv2.convexHull(pixels.astype(np.float32)).reshape(-1,2)


def fit_silhouette(mask,upper_points,plane,rotation_base_color,origin_base_color,k,d,extra_views=()):
    mask=np.asarray(mask,dtype=np.uint8)
    contours,_=cv2.findContours(mask,cv2.RETR_EXTERNAL,cv2.CHAIN_APPROX_SIMPLE)
    if not contours or len(upper_points)<100:
        raise ValueError('Silhouette or measured upper surface missing')
    contour=max(contours,key=cv2.contourArea).astype(np.float32)
    if cv2.contourArea(contour)<100:
        raise ValueError('Insufficient object silhouette')
    observed=sample_outline(contour)
    plane=np.asarray(plane,dtype=float)
    normal=np.r_[-plane[:2],1.];normal/=np.linalg.norm(normal)
    plane_distance=plane[2]/np.sqrt(1+np.sum(plane[:2]**2))
    upper=np.asarray(upper_points,dtype=float)
    heights=upper@normal-plane_distance
    height=float(np.median(heights))
    if not .04<height<.35:
        raise ValueError('Measured top/table separation outside supported upright model')
    initial_center=np.median(upper,axis=0)-height*normal
    initial=np.r_[initial_center[:2],.028,.036]
    low=np.r_[initial[:2]-.12,.008,.008]
    high=np.r_[initial[:2]+.12,.060,.060]
    views=[(contour,observed,rotation_base_color,origin_base_color,k,d)]
    for view in extra_views:
        contours_extra,_=cv2.findContours(np.asarray(view['mask'],dtype=np.uint8),cv2.RETR_EXTERNAL,cv2.CHAIN_APPROX_SIMPLE)
        if not contours_extra:
            raise ValueError('Extra-view silhouette missing')
        contour_extra=max(contours_extra,key=cv2.contourArea).astype(np.float32)
        views.append((contour_extra,sample_outline(contour_extra),view['rotation'],view['origin'],view['k'],view['d']))
    def residual(parameters):
        errors=[]
        for observed_contour,observed_points,rotation,origin,intrinsics,distortion in views:
            polygon=model_outline(parameters,height,plane,rotation,origin,intrinsics,distortion)
            rendered=sample_outline(polygon)
            errors.extend(cv2.pointPolygonTest(polygon,tuple(map(float,p)),True) for p in observed_points)
            errors.extend(cv2.pointPolygonTest(observed_contour,tuple(map(float,p)),True) for p in rendered)
        return np.asarray(errors)
    fit=least_squares(residual,initial,bounds=(low,high),loss='soft_l1',f_scale=1.,
                      x_scale=[.05,.05,.03,.03],diff_step=1e-3,max_nfev=200)
    polygon=model_outline(fit.x,height,plane,rotation_base_color,origin_base_color,k,d)
    render=np.zeros_like(mask)
    cv2.fillConvexPoly(render,np.round(polygon).astype(np.int32),1)
    target=mask>0
    union=int(np.logical_or(render,target).sum())
    iou=float(np.logical_and(render,target).sum()/union) if union else 0.
    a,b,c=plane;x,y,rb,rt=fit.x
    foot=np.array([x,y,a*x+b*y+c])
    grasp=foot+.55*height*normal
    width=2*(rb+.55*(rt-rb))
    return dict(candidate_only=True,optimizer_success=bool(fit.success),evaluations=int(fit.nfev),
                foot_center_base_m=foot.tolist(),axis_base=normal.tolist(),height_m=height,
                bottom_diameter_m=float(2*rb),upper_diameter_m=float(2*rt),
                nominal_grasp_fraction=.55,nominal_grasp_center_base_m=grasp.tolist(),
                nominal_grasp_diameter_m=float(width),mask_iou=iou,
                fitted_view_count=len(views),
                boundary_residual_p90_px=float(np.quantile(np.abs(residual(fit.x)),.9)),
                upper_height_p10_p90_m=np.quantile(heights,[.1,.9]).tolist(),
                outline_pixels=polygon.tolist(),
                limitations=['Assumes upright circular frustum and correct table/top correspondence',
                             'Top depth may be a lid or interior surface; height still needs cross-view verification',
                             'RGB occlusion and segmentation errors can bias diameter; no control authorization'])
