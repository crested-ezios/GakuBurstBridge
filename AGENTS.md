# GakuBurstBridge 工作规约

在 `git-work/GakuBurstBridge` 中，仓库采用五级分支与发布语义：`feature/*` -> `dev` -> `main` -> `vX.Y.Z` tag -> GitHub Release。其中 `feature/*` 用于功能开发或隔离改动，`dev` 是日常开发集成分支工作树，`main` 是经过一段时间验证的 `dev` 快照（基本可用），`vX.Y.Z` 标签是通过验收的正式发行快照，用于发布 GitHub Release。

- 保留现有 Git 历史、真实素材和工作区中已有的其他改动。
- 临时交接与过程记录放在本地 `DevAgents/handoffs/`（已 gitignore）；持久化规范与契约文档放在 `docs/`，不使用 `docs/history/`。
- 远端写入与发布按当前任务授权执行。
- **实机部署与验收边界**：当具备自动化实机验收条件（如已知游戏目录与 `GakuAutoTools`）时，可先备份现有目标文件至 `backup/{timestamp}/`（勿提交入 Git），再部署至游戏目录自行实机验收；不稳定新功能探索验收后默认还原环境，已知问题修复可默认留在游戏目录；无自动化条件时仍不得擅自部署或控制游戏（包括启动/终止/重启游戏、连接游戏进程等）。
- 只允许 MSVC Windows x64 构建与合成测试；ABI 测试只加载本次构建的 Bridge DLL。
- 合成测试前设置 TEMP/TMP 到本次新建的隔离 build 子目录。ABI 测试会写入再删除固定名临时 JSON。
- 构建产物、缓存、测试输入/输出、日志只放 ignored build；不进入源码 allowlist。
- 保持 C ABI v2 兼容、v3 载荷布局、默认关闭实验及 fallback 契约。
- MinHook vendor 的固定版本、逐文件 hash 和许可必须保留。不要把自己的修改冒充未经修改的上游源码。
- **检查点提交边界**：`feat/<name>` 与 `fix/<name>` 完成一轮修改后自动本地提交保持工作区干净（精确暂存本轮文件，不得夹带无关改动）；`dev` 仅在实机验收已通过时自动本地提交，若仅通过离线/合成测试则保留在工作区。
- **上游/PR 规范**：对外提交 PR 时默认不带入 `AGENTS.md` 等本地代理规约文档。
- 验证报告区分构建/合成检查与游戏内验收，不要求重做用户已通过的 GakuMotion 验收。
