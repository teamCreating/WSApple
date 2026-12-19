# WSApple

WSApple 计划在 Windows 上运行 macOS 和 iOS 用户态，并支持直接从 Windows 桌面打开独立应用。两个平台共用由 Rust 与 C++ 实现的 Darwin 兼容核心。

- [架构总览与开发路线图](docs/architecture.md)
- [Phase 0–6 实施与验收手册](docs/phases.md)

Phase 0–4 建立共用基础。Phase 5A 验证完整用户态，Phase 5B 并行验证 Windows 独立应用。Phase 6 验证同一实例在两端切换、数据持久性及性能。

当前阶段为 Phase 0。两个源项目的历史测试结果需要在 WSApple 中重新验证。
