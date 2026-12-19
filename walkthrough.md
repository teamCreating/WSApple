# Walkthrough

## 2026-12-19T17:23:50+08:00 Import iNT under /iNT

Import A-BenLi06/iNT at f1da472727e4a0c861e0e11670fee032a949e8e9 from codex/ios27-userspace. Keep the original Git tree intact under iNT and retain the source commit as the second parent so its history remains available. The existing root readme.md stays unchanged.

## 2026-12-20T01:06:12+08:00 Import WSM under /wsm

Import teamCreating/wsm main at 429c99477066133dc453f884d4fed467cc7fdd5f as a subtree. Retain the upstream commit as a second parent and verify that iNT and the root readme remain unchanged.

## 2026-12-20 02:42:49 UTC+08:00 · WSApple 架构总览与 Phase 0–6 实施路线

将已确认的双目标架构、Rust 与 C++ 模块分工、会话管理和窗口迁移规则整理到 docs/architecture.md。参照 WSM 的阶段验收流程，在 docs/phases.md 记录并行开发线、依赖、通过条件及回归证据。区分上游已有记录与 WSApple 待复测项目，避免以首帧代替实际交互验收。

已检查文档相对链接、两张 Mermaid 图的代码块和各阶段标题。仅更新文档，未运行项目构建或改变开发中的源码。
