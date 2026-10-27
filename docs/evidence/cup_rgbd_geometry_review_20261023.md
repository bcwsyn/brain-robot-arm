# 杯子RGB-D与原时间戳TF核验（2026-10-23）

上轮完成难负例微调和新记录回放，是progress。当前继续三维定位，不重训、不扩大模型验收结论。完整杯子抓取/抬升/返回/恢复仍未完成。

## 本轮实现与实际执行

新增独立只读工具`review_cup_rgbd.py`及4项纯数据测试、`export_cup_bag_tf.py`。采用surgical-change/ros2-piper-debug，不改原检测器、执行器、入口、TF/TCP、限位/碰撞或闭爪力矩，不访问硬件，不启动ROS节点。现有v2候选对原配对5张RGB均输出1个cup框，输入SHA/权重SHA保存于`ros_rgbd_probe/cup_boxes_v2.json`，框仍不是杯体分割。

数据根`/home/johnwick/brain_robot_logs/cup_baseline_20261023.JDqC39/`。复用原`review_depth_registration.project_measured`，从原640×400毫米深度/同帧K投影到320×240原彩色，使用原D与D→C变换及端点缩放；不直接把RGB框索引用于深度图。4项测试覆盖无效深度不是0距离、分布保留、重复深度像素不多计RGB支持、无数据区域返回null。实际4 passed/0.004s，源语法与差异检查通过。

## 实测深度分布（非三维夹持中心）

检测框中央60%诊断区域内有4426–4539深度像素，光轴表面深度中位.295–.296m，P10–P90约.288–.304m。但叠图有效点集中在杯口上端，不能由数量多就判杯身夹持区可观测。

按图像纵向三个区域（不是世界高度）统计：

| 区域 | 深度像素数范围 | 独立投影RGB像素数范围 | 深度中位 |
| --- | --- | --- | --- |
| upper（框高20%–40%，中央60%宽） | 2607–2681 | 729–759 | .299–.300m |
| middle（40%–60%） | 1763–1911 | 517–545 | .289–.290m |
| lower（60%–80%） | 0–20 | 0–11 | 一帧null，其余.283–.284m |

不把depth像素数当RGB覆盖率；不同分辨率会多点投到同一RGB像素。lower极少量点不能确认属于杯身外壁，不能填补空洞或将其当杯底。输出`cup_depth_review/`与`cup_depth_band_review/`含原配置SHA、原Info、戳和逐框结果/叠图；`grasp_center`明确null。

## 原图时间戳TF和已发布标定链核对

原五帧位于cycle1 bag时间范围内。只读sqlite，加载原/tf与/tf_static，在各自RGB/depth原戳查询`base_link←camera_color_optical_frame`和`base_link←camera_depth_optical_frame`，5组均成功，无latest替代。未调用ROS服务或启动节点。

同RGB原戳记录的`raw_color_info`时间差全部0；当前模型按原320/640端点缩放后K误差0、D误差0。用对应base←color/depth合成D→C与配置比较，R最大元素差1.464e−9，平移差约4.891e−10m。说明所用参数与当时已发布模型一致，不是独立实物外参精度验收；RGB/depth异戳组合仍依赖原静止窗口已满足的条件。

原件`recorded_camera_tf.json`、`recorded_calibration_comparison.json`。TF工具初版遍历所有消息blob，后SQL限制只取三个相关topic；实际优化版重跑rc0，5组查询与初版JSON完全一致，结果`recorded_camera_tf_filtered.json`。没有重复采集或用优化削减查询范围。

## 已有杯径方法对观测表面的实际尝试

按原戳TF将中央诊断点转到base_link。表面点中位XYZ约(.3704–.3711,.0751–.0764,.2170–.2173)m；Z的P10–P90约.2149–.2202m。这里只是可见表面的统计，不是实际杯心。

复用现有`fit_local_diameter`，在该观测表面高度带作诊断；五帧均拒绝`no well-supported circular cross-section`。该点集接近杯口内部/上端表面，不能当杯身圆柱侧壁。`cup_surface_world_review.json`保留全部拒绝，`actual_grasp_center:null`；不放宽原拟合规则或采用拟合失败的直径/固定仿真尺寸。

## 下一步

已有可靠上端深度和清晰RGB轮廓，可核验直立杯体/杯口边缘与桌面约束，再估计实际夹持高度处的外轮廓；必要时从原bag其他已拍视角补齐，而非持续要求近距新深度或让用户重测。必须区分上端表面、杯口外缘、杯身与真正两指夹持中心，不能直接拿本轮(.371,.076,.217)发抓取命令。

当前候选/工具尚未接入原自动控制，实体动作0。表面估径失败不等于硬件故障，也不重开CAN/固件支线。生产成功方块快照保持；回退只停用离线工具，不动主线。

## Git保存策略

main当前9d867007已包含首轮工具。另一个新index.lock（inode7558，0B，15:52:14）仍在，Linux侧检查不能证明Windows宿主无写入者，不再反复隔离新锁。采用**同一规范仓库的独立分支与仓库外临时索引**保存本轮文件；不新建另一个仓库、不切换工作树、不动主索引/main、不强推。临时索引从当前HEAD构建，只包含本轮明确工具/证据与两条独立备注，其余用户dirty不夹带。实际分支/hash及检查以工具输出为准，未推送GitHub。
