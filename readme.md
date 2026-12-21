# WSApple

WSApple 计划在 Windows 上运行 macOS 和 iOS 用户态，并支持直接从 Windows 桌面打开独立应用。两个平台共用由 Rust 与 C++ 实现的 Darwin 兼容核心。

- [架构总览与开发路线图](docs/architecture.md)
- [Phase 0–6 实施与验收手册](docs/phases.md)
- [Phase 1 固件准备、数据目录与验收记录](docs/phase1.md)
- [Phase 4 系统引导、按需服务与故障隔离](docs/phase4.md)
- [Phase 5B iOS 快捷方式、独立窗口与验收记录](docs/phase5b-ios.md)

Phase 0–4 建立共用基础。Phase 5A 验证完整用户态，Phase 5B 并行验证 Windows 独立应用。Phase 6 验证同一实例在两端切换、数据持久性及性能。

Phase 1 已提供统一的 `wsapple prepare`、`verify` 和 `run` 入口。在 PowerShell 7 中运行 `cargo build --locked --release` 构建工具，运行 `./test.ps1 -Suite Phase1` 复测两个平台的合成样本。

Windows 11 x64 上已通过 iOS 27.3（24C69）与 macOS 27.3（26C62）真实 IPSW 提取、缓存校验、三类数据环境重开和客体写保护测试。macOS 使用静态 ARM64 探针。详见 [Phase 1 验收记录](docs/phase1.md)。Windows 10 22H2 和 ARM64 宿主仍待验证。

Phase 4 的 `wsapple session` 先引导系统，再按应用需求启动服务。两端均已用真实固件验证系统通知服务和应用故障隔离。运行 `./test.ps1 -Suite Phase4` 可复测无固件用例，提供 `-IosSysroot` 和 `-MacRuntime` 可复测[两端的完整会话](docs/phase4.md)。
