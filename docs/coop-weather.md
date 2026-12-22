# 房间协议 59 和天气特效

## 新增可同步功能

房主决定、只关心最新值的小状态，参照 `src/gpufx/weather_sync.h` 定义固定宽度的 State 和 Read、Valid、Apply、Clear。消息头由 AutoSnapshot 填写。不要把指针、未初始化的填充、进程内对象句柄放进 State。选择独立的 Magic 和 Version，在 `RegisterPluginChannels` 中登记一次 `AutoSnapshot<Schema>::Describe()`。使用现有可靠通道。初次加入、重连和数值变化自动发送，拥塞时只保留待发给该成员的最新状态。仅接受房主的合法快照。消耗道具、生成单位等每次都需执行的操作仍用事务通道。

支援会话建立且全员就绪后停止周期 Hello。资源清单变化发 variants。只有失去握手的成员才被请求重新协商，房间、任务或会话重建时仍需校验。与旧房间协议隔离。

## 画面验证

开启 GpuFx。银之人原生流星发布后，天空出现有亮头和尾迹的流星，末次发布后七秒内淡出。各端本地绘图，只同步阶段，不创建伤害实体。

### 圆环回溯

本机 Root.cpk 的 MISSION/EDF6 下共核对 190 份 MISSION.AC。只有 M011、M039、M066、M099 进入这条同步结局分支。编号为脚本目录名。四关都把 GrandMother 的弱点组索引 2 绑定为 ring_weak，破坏条件成立后才执行结束事件。M123 的多弱点破坏不走这条链。

1. 在 Factor_ObjectDestroy 注册时记录弱点身份和部件坐标，命中时从弱点定位矩阵更新光源位置。只登记，不播放。没有本地命中样本时用登记坐标。
2. 同步事件让队员看向弱点，再执行独有的 BE013_063 对白指令。收到指令才出现局部辉光，不依赖音频播放或语种。
3. 同一光照工具依次设置雾色、背景雾、雾距。第三步完成才扩散折射波。保留通常的战斗破坏效果和普通开门。
4. M011 等待 BE013_066 语音和后续 0.5 秒，另三关等待 5 秒。由原脚本调用 WhiteOutMessage，窗口 Show(25,2) 时交接，保留文字、ResetScene 和 MissionClear_TimeMachine。全程不产生实体、引力或伤害。

原生入口以 Steam 678CCB46 为准。验收时需分别查看弱点在屏幕侧面、背向圆环和字幕交接，核对日志中的 history cue、wave、story。

近场水面根据 SeaAt 和雨天射线网格绘制。每帧最多更新 16 个样点，25×25 格，间距 1.35 米。地面缺失和边界视为排水口，坡面、深坑不画浅水。弹着和爆炸产生扩散波，水面受场景深度遮挡。这是视觉效果，不修改游泳、碰撞或地形高度。

离线目标 atmosphere、weather_sync、support_protocol、plugin_net、gpufx_gpu、gpufx_shapes 和 mod_room_isolation。实机另验原版任务的触发和退场、雨中洼地与坡道、多人中途加入以及不同 NAT 下的直连路径。
