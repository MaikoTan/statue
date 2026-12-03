# Statue (WIP)

面向 NixOS / Wayland（KWin 6.8+ 优先）的轻量级类 Snipaste 截图与贴图工具。

> 当前处于早期开发阶段（WIP）。

## 构建与运行

```bash
nix develop -c cmake -S . -B build -G Ninja
nix develop -c cmake --build build
nix develop -c ctest --test-dir build --output-on-failure
```

或直接构建 Nix 包：

```bash
nix build
```
