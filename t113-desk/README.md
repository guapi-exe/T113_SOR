# DSC 板端工程

- [项目目录、构建和测试](../README.md)
- [运行时与设备 API](device/README.md)
- [卡片接口](docs/CARD-SDK.md)
- [副屏接收器](tools/streaming/receiver/README.md)
- [工厂镜像构建](tools/factory_image/README.md)

生成单独的应用包时，`tools/make_device_release.py` 从 `device/include/desk.h` 读取开发版本。按 [tmux 来源说明](assets/tmux/SOURCES.md) 恢复 `assets/tmux/usr`，用 `assets/tmux/runtime-manifest.json` 中的 SHA-256 核对。工厂镜像使用经过校验的基础资源包，无需另行恢复该目录。图标、词库和字体相关的生成头文件已纳入源码，常规编译无需安装前端依赖。
