# WSApple

WSApple 计划在 Windows 上运行 macOS 和 iOS 用户态，并支持直接从 Windows 桌面打开独立应用。两个平台共用由 Rust 与 C++ 实现的 Darwin 兼容核心。

- [架构总览与开发路线图](docs/architecture.md)
- [Phase 0–6 实施与验收手册](docs/phases.md)
- [Phase 1 固件准备、数据目录与验收记录](docs/phase1.md)

Phase 0–4 建立共用基础。Phase 5A 验证完整用户态，Phase 5B 并行验证 Windows 独立应用。Phase 6 验证同一实例在两端切换、数据持久性及性能。

Phase 1 已提供统一的 `wsapple prepare`、`verify` 和 `run` 入口。在 PowerShell 7 中运行 `cargo build --locked --release` 构建工具，运行 `./test.ps1 -Suite Phase1` 复测两个平台的合成样本。

合成回归和真实 iOS 27.3 系统目录验证已通过。完整 iOS IPSW 提取、真实 macOS 固件及 Windows 10 22H2 仍待验证。Phase 0 的执行基线单独记录。
