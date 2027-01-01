# 文档索引

| 目录 | 内容 | 新文档放这里的条件 |
|---|---|---|
| [manual/](manual/README.md) | 功能手册 | 玩家能用到的功能、按键、设置；新增 ini 键必须写进来，selftest 会查 |
| [re/](re/) | 逆向笔记（`*-re.md`），新兵种的在 `re/newclass/` | 游戏原版代码的结论，带地址和依据 |
| [notes/](notes/) | 技术笔记 | 文件格式、模型管线、联机协议、性能等本项目自己的实现说明 |
| [plans/](plans/) | 方案与功能设计（`plan-*`、`feature-*`、`design-*`） | 动手前的方案和取舍 |
| [feedback/](feedback/) | 用户反馈原话与处理记录 | 按日期命名：`feedback-<日期>-<主题>.md` |
| [reviews/](reviews/) | 审查与审计记录 | |
| [data/](data/) | 武器 ID 表、中文武器名（CSV） | 生成器和测试会读 |
| [evidence/](evidence/) | 截图证据 | |
| [agent/](agent/) | 给编程代理的细则、拍板台用法 | |

`docs/` 根目录只放这份索引。

常用入口：[多语言](notes/i18n.md) · [常驻实机测试](notes/live-tests.md) · [模块登记](notes/module-registry.md) · [逆向总笔记](re/re-notes.md) · [代理细则](agent/agent-rules-detail.md)

## 录制与模拟

- [同线程录制、窗口有效期和测量开关](notes/picture-record.md)
- [命令环与可见性写入](re/render-ring-writers-re.md) · [画面侧读取的活对象](re/picture-live-reads-re.md)
- [粒子、天气和界面调用](re/picture-effects-ui-re.md) · [界面混合与回放限制](re/picture-ui-layer-re.md) · [插件自绘读写清单](notes/picture-draw-inputs.md)
- [联机与 VR 插件的交接点](re/picture-thread-plugins-re.md) · [对象状态与抓取](re/object-flags-and-grab-re.md)
