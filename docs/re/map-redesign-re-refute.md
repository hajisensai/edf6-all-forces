# 阶段 0 反驳抽查（havok / addbody / rabtex / fmbrt）

抽查方法：在 `D:\APP\edf6-all-forces\vanilla-code` 用 `python -B vanilla.py show|refs|vtable` 逐条核对各笔记标 proven 的关键 RVA 与偏移。只核汇编，不看伪代码。

## 结论总览

- 没有发现会推翻方向的错误。被抽查的 RVA、vtable 槽号、结构体偏移、D3D 描述字段大部分与汇编一致。
- 找到 2 处表述错误，1 处证据不足（标 proven 但关键一环没追到）：
  1. havok：「hknpWorld 是 *(g+0x68)+0x20（vtable 0x18BC9C0），写接口在 world+0x18」自相矛盾。见下文 H-1。
  2. havok：「quality 库由 hknpWorld 构造函数 0xDA2720 创建」：0xDA2720 是一条 call 指令，不是函数入口。见下文 H-2。
  3. addbody：「文件自带层位会在 Preload_Fmex ctor 中被覆盖成 0x11」：只核到 0x11 被算出来并传进 0x13F400，没有核到它写进每条 body cinfo+0x10。见下文 A-1。

## havok

已核（汇编一致）：
- vtable 0x18BC740 = `.?AVhknpWorld@@` object offset 0x18（写接口子对象）。slot 11=0xDA5FB0，12=0xDA8B00，13=0xDA58F0，14=0xDA5170，15=0xDA72A0，16=0xDAE1B0，34=0xE51380，37=0xE51280。
- 0xE51280（setBodyQuality）：命令 0x190200；`imul rsi, id&0xFFFFFF, 0xB0; add rsi,[iface+0x20]`；比较/写 `byte [rsi+0x89]`=r8b；第 5 参数 [rsp+0x70]==0 时调 vtbl+0x178；之后调 0xE52080（0xE5133F）和 0xDAA430（0xE51352）。
- 0x6ED2D0：`[rcx+0x100]→+0x58→lea +0x18`，edx=[rcx+0xF0]，r8=dl，r9=0，[rsp+20]=0，`call [vtbl+0x128]`。
- 0x6ED51C `mov edx,3` → 0x6ED2D0；0x6ED57E `movzx edx, word [rax+0xCC]` → 0x6ED2D0（注意是 word 读，quality 是 u8，高字节被截掉）。
- 运行时 +0x128 调用：0x2C58BE r8b=1，0x3C2B3C r8b=7，0x3F9623 r8b=8。
- 建体立即数全部落在 desc+0x26：逐个回溯 0x11B0780 的 rcx 基址：0x2FA768 [rbp+0x196] 基址 rbp+0x170（0x2FA7A4 作 r8 传 CreateBody）；0x4CDC93 [rbp+0x36] 基址 rbp+0x10（0x4CDC89）；0x42B999 [rsp+0x56] 基址 rsp+0x30（0x42B8D1）；0x528C95 [rbp+0x136] 基址 rbp+0x110（0x528BBF）；0x534014 / 0x6571AD [rbp+0x86] 基址 rbp+0x60（0x533F69 / 0x657091）；0x6DA59D [rbp+0x56] 基址 rbp+0x30（0x6DA4EE）。
- cinfo 布局（0xDA0A10，cinfo=desc+0x10）：+0x08 dword=0（flags），+0x10 dword（filterInfo，SetFilterInfo 0x11B1880 写 desc+0x20 印证），+0x14 u16（materialId），+0x16 u8 默认 0xFF（qualityId），+0x88 u16 默认 0xFFFF（motionPropertiesId）。
- 0x17D2A0：desc 在 rsp+0x70（rbp=rsp+0x100）。从文件条目逐字段拷：+0x08、+0x0C、+0x10、+0x14、+0x16…；0x17D52F 之后把 desc+0x24（materialId）和 desc+0x98（cinfo+0x88，motionPropertiesId）写 0xFFFF；flags（+0x08）原样拷贝。desc+0x180（rbp+0xF0）、+0x190（rbp+0x100）被赋 shared_ptr。0x17D644 call 0x11AC750，0x17D64C `lea rcx,[r14+0x80]` 后 call 0x17CD80。
- 0x153EB0：`add rcx,0x1240; jmp 0x17DD40`。

H-1（表述错误，可能误导实现）：
- vtable 0x18BC9C0 是 `.?AVhknpWorld@@` **object offset 0x20**，0x18BC740 是 object offset 0x18。两个都是同一个 hknpWorld 对象里的子对象。
- 包装 0x6ED2D0 / 0x11B1AA0 / 0x11B1A70 都是 `iface = [World+0x58] + 0x18`；0x11ACA35 也是 `[r15+0x58]; add rcx,0x18`。所以 `*(g+0x68)` 就是 hknpWorld 对象起点，写接口 = `*(g+0x68)+0x18`，读接口 = `*(g+0x68)+0x20`（src 里 heli.cpp:365、bullet_expand_cull_logic.h:94 称之为 reader interface）。
- 笔记把 `*(g+0x68)+0x20` 叫「hknpWorld」再说「写接口在 world+0x18」，照字面会算成 +0x38，那是 iface+0x20 = body 数组指针所在位置，取错就是野指针。实现时一律用 `*(g+0x68)+0x18`。

H-2（地址标错）：
- `refs E13BA0` 唯一调用是 0xDA2720，它是函数 0xDA2020（.pdata [0xDA2020,0xDA3139)）里的一条 call，不是函数入口。紧接着 0xDA272C..0xDA2737 有另一条分支：直接取 cinfo+0x60 的现成 quality 库写进 [rbx+0x930]。所以 world+0x930 要么新建、要么用 worldCinfo 给的库，不是「总由 0xE13BA0 新建」。不影响插件改 quality 的入口。

没核：14 个预设各自的 flags 值、车辆 / Cling 虫各对应哪处 7、0xE5CF59 的 0x2000 语义（笔记本身已标推断）。

## addbody

已核：
- 0x11AC750 内 0x11ACA35..0x11ACA49 `[r15+0x58]+0x18` 调 vtbl+0x58（slot 11 createBody）；0x11ACA4C `cmp byte [rbx],0` 后 0x11ACA67 调 vtbl+0x68（slot 13，r8d=1）；0x11ACA6A 分配 0x110。`refs 11AC750` 共 21 个 call，与笔记一致。
- **补充**：BodyCreateInfo ctor 0x11B0780 默认就写 `byte [desc+0]=1`，也就是默认会 addBody；+0x180..+0x1A0 清零；+0xC0、+0x110 分别构造 material / motion properties 模板。0x108DB0 那条路径是主动改成 0。
- 0x11B1AA0 / 0x11B1A70：取 +0x100→+0x58→+0x18，edx=[+0xF0]，r9d=0，`jmp [vtbl+0x110]`（slot 34 0xE51380）。0xE51380 内 `imul 0xB0` 后读 [rbp+0x78]（body 的 shape）。命令 id 0x160200 我没在前 60 行抓到，没核。
- 0x11B1710 RemoveFromWorld：读 [rbx+0xF0] 后 `call [rax+0x80]`（slot 16 = 0xDAE1B0）。与笔记一致。
- 0x106120 = `0xD929F0(ecx=0x11, edx=0, r8=0, r9=0)`；0x152EA7 调它，结果 0x152EAC 作 r9d 传入 0x13F400（rcx=rdi，rdx=r15+0x1240，r8=r15+0x1200）。

A-1（proven 证据不足）：
- 「文件里的层位被覆盖成 0x11」只核到上面这一步。0x13F400 开头有 `[rcx+0x20]==1` 的特例分支（跳 0x13F75F），主循环按 0x98 步长遍历 [r14+0x10] 并调 0x1800F0 / 0x13E100 建一份新数组；在我看到的 80 行里没有把 r15d 写进条目 +0x10 的指令。0x17D2A0 拷 cinfo+0x10 用的是文件条目里的值（0x17D41F）。所以「运行时 filterInfo=0x11」要么由 0x13F400 后段写入、要么另有地方写，目前应降为「强推断」，需要读完 0x13F400 后半段或实机读一个地图 body 的 +0x10（hknpBody 里的 filterInfo）确认。对 A3 的影响：插件新建托底体时自己用 0xD929F0(0x11,…) 设 filterInfo，不依赖这一条。

## rabtex

已核：
- 0x110F110 序言：8 次 push 后 `lea rbp,[rsp-0xE8]`，所以 rbp+0x160 = 入口 rsp+0x38 = **第 7 个参数**（第 3 个栈参数）。笔记写「第 7 个栈参数」用词不准，含义正确。
- 0x110F63D `mov rcx,r14; call 0x195D30`（0x110F640）；0x110F645..0x110F650 `rcx=[r14]（head）; cmp [rax],rcx; jne 0x110F704`，即命中才走第二次查找；0x110F70F 再 call 0x195D30，0x110F717 `rbx=[node+0x48]`。未命中路径 0x110F6FF `mov rbx,r15`，r15 在 0x110F17B `xor r15d,r15d` 置 0。thunk 方案在控制流上成立：thunk 第一次返回池节点后，代码会自然走第二次查找；但**第二次查找也必须被同一个 thunk 替换**，否则第二次在本档案表里查不到，会返回 end 并把 head 当节点读 +0x48。笔记已写两处都改，这点要在实现里守住。
- 0x110B23E..0x110B272：`call r14` 的第 8 个参数（[rsp+0x38]）是 r15；无 .lod. 时 0x110B23B `r8=rsi`，rsi 在 0x110B16B `xor esi,esi` 为 0。
- 0x1110F2A `test rbp,rbp`（不是直接 test r8，是先前拷入 rbp 的那一份），0x1110F4E 调 0x1133C50，0x1110F7B 调 0x1134B10。0x1134CCF 调 0x71230，0x1134CD7 `cmp eax,-1`，-1 时 0x1134CDC `xor dil,dil` 后返回 false。

没核：0x110B460 的两个全局参数在 0x6BC075 / 0x7A052A 是否完全相同、0x1133950 里有没有画质判断（笔记自己也说没有穷尽）。「HD 无条件读入」的结论依赖后者，我没有找到反例，但也没有逐条核。

## fmbrt

已核：
- 0x115F9B1..0x115F9BC：ByteWidth=r9d*r8d（stride×count），Usage=[rsp+0x44]=0（DEFAULT），qword 写 [rsp+0x48]=1 → BindFlags=1（VB）、CPUAccessFlags=0。
- 0x115FDDD..0x115FDF8：ByteWidth=r8*2（u16 index），qword [r11-0x20]=2 → BindFlags=2（IB）、CPU=0。
- 0x1116851..0x111686B：Usage=0，Bind=0x88（SRV|UAV），Misc=0x40（STRUCTURED），stride=r8d。
- 0x10C940 call 0x10D8A0 后 0x10C946..0x10C986 释放 [rsp+0x58] 缓冲（0x12D85EC）。
- 0x10F8A0 `rax=[mesh+0x28]; ebx=[rax+0x28]`（index count），0x10F8CE `call [rax+0x60]`（ID3D11DeviceContext slot 12 DrawIndexed）。
- `refs 542860`：0x23250E、0x429DD7、0x5425D6、0x5427BF、0x543326，共 5 处。0x5426BD `xmm6=[rdi+0x58]`，0x5427B3 `movaps xmm3,xmm6` 后 0x5427BF 调 0x542860；0x54279A 调 0x11A70B0。0x5428D3 `movups xmm9,[rcx+0x30]`（爆心）。0x542FD4 call 0x541FF0，0x54301D call 0x543920，0x543ACE/0x543ADE/0x543AEE 依次调 vtbl+0x50/+0x48/+0x58。vtable 0x176A650 = MapObject_Base，slot 9=0x127160，slot 13=0x1267A0。

没核到：GDI+0x60 的 0x02 / 0x01 位含义。0x542860 里能看到的是 0x542B67 `test word [rsi+0x60],0x1000`（为真跳 0x542CC0），rsi 是否就是 GDI 也没追。过滤条件「GDI+0x60 & 2」实现前应再核一次。

## 对阶段 2 的影响

- 只有 H-1 需要立刻改写法：写接口取 `*(g+0x68)+0x18`，读接口 `+0x20`，不要叠加。
- A-1：托底体的 filterInfo 由插件自己算，不依赖「地图体运行时被改成 0x11」。若要按同层判断（比如复用地图条目 cinfo 模板），先实测地图 body 的 filterInfo。
- rabtex 的 thunk 必须同时替换 0x110F640 和 0x110F70F 两处，只换一处会读 end 哨兵的 +0x48。
