#pragma once

namespace crew {
// 插件启动时调用（ini TexturePool，默认 1）：贴图共享池（texture_pool_logic.h、docs/map-redesign-re-rabtex.md §3.1 / §6）。
// 把材质绑定 0x110F110 里两处 call 0x195D30（0x110F640 / 0x110F70F）一起换成 PoolFind，地图 RAB 打开点 0x1907AC 换成
// 先按索引 Mods/MAP/_SHARED.IDX 打开这张地图要的池组 Mods/MAP/_SHARED_<KK>.RAB、放掉不要的组，再打开地图。
// 全有或全无：任何字节不符就一处不改，记一行 TEXPOOL REFUSED；索引或它点到的组文件不存在（安装坏了）记一行、不改。
// ini 为 0 时什么都不改；运行中改成 0 则之后的地图不再开组，PoolFind 只原样转发。
bool InstallTexturePool() noexcept;
}  // namespace crew
