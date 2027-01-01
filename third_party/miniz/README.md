# miniz 3.0.2

- 来源：https://github.com/richgel999/miniz/releases/download/3.0.2/miniz-3.0.2.zip（单文件发行包，原样未改）
- 压缩包 SHA-256：`ada38db0b703a56d3dd6d57bf84a9c5d664921d870d8fea4db153979fb5332c5`
- 许可：MIT，见 [LICENSE](LICENSE)
- 用途：游戏内反馈的日志包（`src/feedback_core.h`）只用它的 deflate 压缩；压缩包目录结构由本仓库自己写，
  编译时关掉归档、文件和 zlib 同名接口（`CMakeLists.txt` 的 `edf6miniz`）。
