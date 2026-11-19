# 项目进度与接力入口

本仓库唯一持续更新的总进度与总实验记录是 `docs/PIper_PROGRESS.md`。Windows 路径为 `C:/ub/docs/PIper_PROGRESS.md`，同一共享仓库的 Ubuntu 路径为 `/mnt/hgfs/ub/docs/PIper_PROGRESS.md`。

- 开始或恢复任务前，先检查 Git 状态和最近提交，读取该文件的 `CANONICAL_CURRENT_BEGIN` 至 `CANONICAL_CURRENT_END`，再按当前任务定点读取后面的实验记录、证据和相关源码。
- 每轮将已做动作、实际验证、失败或阻断、证据路径、版本和下一步更新到同一文件；当前摘要注明事实发生日期，不能把历史快照当作今天的硬件状态。
- `CODEX_TASK_PROMPT.md` 保存长期规则，`CODEX_HANDOFF.md` 只作接力导航，`docs/PIper_DECISIONS.md` 保存决策理由；这些文件不另维护一套当前实验状态。
- 总记录固定在上述路径。原 `log/CODEX_COLLAB_CURRENT.md` 仅为兼容导航，`log/` 和真实运行日志目录用于原始证据，不保存唯一进度。历史归档中“只维护本总记录”及旧路径均按本规则解释。
- 收尾核对 `docs/PIper_PROGRESS.md` 已被 Git 跟踪且未被忽略，定向提交本轮改动；未提交、未推送或原件未归档时如实说明。保留用户既有修改，不全量暂存，不提交隐私、密钥、录包或大运行制品。
- 新试次须核对现场新鲜状态及任务适用的原保护；文档迁移和历史成功记录不构成新的实机运动授权。
