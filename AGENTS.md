# GakuBurstBridge 工作规约

在 `git-work/GakuBurstBridge` 中，仓库采用五级分支与发布语义：`feature/*` -> `dev` -> `main` -> `vX.Y.Z` tag -> GitHub Release。其中 `feature/*` 用于功能开发或隔离改动，`dev` 是日常开发集成分支工作树，`main` 是经过一段时间验证的 `dev` 快照（基本可用），`vX.Y.Z` 标签是通过验收的正式发行快照，用于发布 GitHub Release。

- 保留现有 Git 历史、真实素材和工作区中已有的其他改动。
- 临时交接与过程记录放在本地 `DevAgents/handoffs/`（已 gitignore）；持久化规范与契约文档放在 `docs/`，不使用 `docs/history/`。
- 远端写入、发布与部署按当前任务授权执行。
- 不得部署到游戏、启动/终止/重启游戏、连接游戏进程或加载游戏 DLL。
- 只允许 MSVC Windows x64 构建与合成测试；ABI 测试只加载本次构建的 Bridge DLL。
- 合成测试前设置 TEMP/TMP 到本次新建的隔离 build 子目录。ABI 测试会写入再删除固定名临时 JSON。
- 构建产物、缓存、测试输入/输出、日志只放 ignored build；不进入源码 allowlist。
- 保持 C ABI v2 兼容、v3 载荷布局、默认关闭实验及 fallback 契约。
- MinHook vendor 的固定版本、逐文件 hash 和许可必须保留。不要把自己的修改冒充未经修改的上游源码。
- 修改完成并实际验证后本地提交，精确暂存本轮文件；不得夹带无关改动。
- 验证报告区分构建/合成检查与游戏内验收，不要求重做用户已通过的 GakuMotion 验收。
