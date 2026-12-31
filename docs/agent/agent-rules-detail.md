# Agent 规则细则

[CLAUDE.md](../../CLAUDE.md) 只放每轮都要遵守的规则，这里放展开的做法和背景。CLAUDE.md 里提到「见细则」的条目，具体内容在这里。

## 子代理与额度

- 子代理类型定义在 `.claude/agents/`，每种只带实际用到的工具，省得每轮都重读工具说明。模型由 `tools/claude_hooks/subagent_model_router.py` 按类型定死，`general-purpose` 和省略类型会被改派到 `general`。workflow 里的 `agent()` 由 `tools/claude_hooks/workflow_agent_type_default.py` 默认补上 `agentType: 'general'`。
- 额度（2026-11-24 统计）：主会话约占本仓库 Claude 用量的 87%，其中 3/4 是每轮重读整段上下文。所以 `.claude/settings.json` 把主会话的压缩窗口设成 30 万（顶层和 `modelSettings` 各一份，盖过全局的 40 万），子代理定义里设成 20 万。拿 54 次真实压缩比较前后各 30 次工具调用：压缩后出错没有变多，重读旧文件平均只有 1.4 次。缓存 TTL 和缓存失效的情况已经核过，没有问题。

## 构建

- `build.cmd` 先经 `tools\msvc-x64-env.cmd` 找到 VS x64 工具链（含 VS 自带的 CMake / Ninja），再执行 `cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo` 和 `cmake --build build`。
- 编译缓存（`cmake/compiler_cache.cmake` + `tools/cc_launcher.py`）：PATH 上有 sccache（`winget install Mozilla.sccache`）时，每个 C++ 编译都经它走，所有 worktree 共用一个缓存目录 `%LOCALAPPDATA%\edf6-sccache`（10 GB，`SCCACHE_DIR` 可改）。`SCCACHE_BASEDIRS` 设成本 worktree 根目录，所以别的 worktree 编过的同一份源码也能命中；命中时 cl 回放的 `/showIncludes` 头文件路径会被改写回本 worktree，ninja 的头文件依赖不会指向别的 worktree。调试信息用 `/Z7`（嵌进 .obj，sccache 才能缓存）；测试 / 工具 exe 不生成 PDB、关增量链接，插件 DLL 照旧带 PDB。每个 check.py 的 Job 起自己的 sccache server（端口按 worktree + Job 算），Job 结束 server 跟着结束，不会被别的会话杀掉。`-DEDF6_SCCACHE=0` 关掉缓存，`-DEDF6_SCCACHE=<路径>` 指定 sccache；没装 sccache（CI）时照常直接编译。sccache 不缓存 PCH（`/Yc` `/Yu`），所以不用 PCH；unity build 会让改一个文件重编一大块、也让缓存失效，也不用。
- 游戏插件 DLL 和 `edf6cmpl` 用静态 CRT。测试 / 工具 exe 由 `cmake/toolcrt.cmake` 改成动态 CRT（链接 `edf6common_dyn`，避开杀软误报），新加的 exe 不用手动处理。

## 验证

- **远端执行（2026-12-05 起，用户：「把测试和编译放到pve那边吧」）**：`python tools/remote_check.py [check.py 参数]`。流程：用临时 index 把 worktree 打成一个快照提交（HEAD + 未提交 + 未跟踪未忽略的文件，真实 index 和工作区不动）→ `ssh <PVE> edf6-winvm acquire <id>` 拿租约（PVE 侧 `/usr/local/sbin/edf6-winvm`：VM103 上没有 Fushi 编译进程、`fushi-dist/work*/.git/fushi-dist/lock` 不存在时，才把 VM103 休眠到盘并启动 VM104；只探测一次，Fushi 忙或别的会话正在开关构建机就几秒内以退出码 3 返回，不排队，`remote_check.py` 随即自动在本机跑同一件事：`check.py`，或 `--write-labels` 的 configure → `test_domains.py --write` → configure；2026-12-14 用户：「构建机改成秒探测一次，然后弄不上就不弄了，自动化」）→ 拿到租约后拒绝 `--no-build`（退出 2，槽位的编译产物可能来自别的提交；忙时本机回退仍接受）。本机解析 `--base`，默认用快照与本机 `origin/main` 的共同祖先，找不到就用 `--full`。把快照与选测基底按各自提交号推到构建机 `C:/w/edf6.git` 的 `refs/heads/slot/<工作树名>/<提交号>`（战斗测试只推指定提交），由 `pylib/vm_slot.py` 在 `C:/w/slots/s1`～`s4` 四个固定工作树中优先复用同名槽位，再按最久未使用的顺序尝试。脚本始终保留四个工作树和其中的 `build/`，切换提交前把已跟踪改动和未忽略的未跟踪文件存入 `stash` 并打印提交号。四槽共用常驻的 `slots/stash.lock`，从保存前锁到确认提交号，等 60 秒仍拿不到就跳过该槽。异仓工作树、损坏的 `.git` 和重解析点跳过。整个会话持有 `session` 锁，切换提交和执行命令时另持 `busy` 锁，执行前核对 `token` 和 `HEAD`。Windows 上 `hold` 和 `run` 各用独立的 Job，退出时终止子进程。持双锁时把缺少 `.git` 的目录改名为 `sN.broken-<纳秒时间戳>`，若裸库已有指向该槽位的残留登记，另存为 `sN.gitdir-<纳秒时间戳>` 后重建，核对仓库后将遗留的 `index.lock` 改名为 `index.lock.stale-<纳秒时间戳>`。四槽全忙退出 3，槽位不可用或磁盘不足 15 GiB 退出 4，身份或提交不符退出 5。连接断开时结果作废。`--write-labels` 把两个文件都取到本机临时目录并恢复远端文件；若本机任一文件与快照不符，保留临时目录并退出 5，否则逐个原子替换。`--dry-run` 和帮助只返回检查退出码，不取日志。正式检查实时回传输出，日志取回到 `build/remote/<快照前十位>-<YYYYMMDD-HHMMSS>-<四位随机十六进制>/`，取回失败保留原检查错误码，检查成功时改为 6。租约每 4 分钟续一次，结束（含 Ctrl+C）交还；PVE 的 `edf6-winvm-reap.timer` 每 5 分钟清掉 15 分钟没续的租约，没有租约就关 VM104、恢复 VM103。构建机：Windows Server 2025 评估版、VS Build Tools 17.14、CMake 4.3.3、Python 3.12.7（包同开发机，含 PyInstaller）、Git（OpenSSH 默认 shell 是 Git Bash）、sccache、qemu-ga（PVE 能正常关机）；游戏文件只有原版（`C:/game/EDF6`：Root / Chunk01 / Chunk02 / DX11.cpk、EDF.dll、EDF6.exe、完整 SOUND；`C:/game/EDF5`、`C:/game/EDF41` 同理，4.1 另有 `mods/Plugins/subtitles*`），模型包在 `C:/models`（`EDF6VC_MODELS`），但不含仓库 `models/` 已入库的同名目录（目前只有 `cockpits/`）：`obj_model.model_roots()` 把 `$EDF6VC_MODELS` 排在仓库 `models/` 前面，拷进去会盖住入库的新版（2026-12-05 开发机模型目录里那份旧 cockpits 让 cockpit_build 在构建机红过）。**没有 `Mods/`，也不该有**：测试只能依赖「仓库 + 原版游戏文件 + 模型包」，要安装产物就在测试里用安装器的同一代码现场生成（临时目录 / 内存），不读开发机装过的 `<game>/Mods/`——那是一台机器某个时刻的安装状态，记录按它生成在别的机器上必然过期（2026-12-05 spawn_catalog / menu_graft / destruct_data 就是这样改的）。游戏或模型包更新后要重拷。配置里 `EDF6_GENTLE_CORES=12` 让专用机用满核。实机测试（gamequeue / drive.py / run_test.py）仍在开发机。
- **源码守卫用 Rust 写**（`guards/`，2026-12-25 用户：「别用 py 了，慢飞了」）：一个 exe，一个守卫一个 `guards/src/<名字>.rs`，在 `main.rs` 的 `guards!` 里登记。`READS` 写明它读哪些文件，读别的会直接报错，`test_domains.py` 也按它选用例。单跑：`cargo run --release --manifest-path guards/Cargo.toml --target-dir build/guards -- <名字>`。
- **测试不往 Claude 云端机器（Linux）派**（2026-12-25 实测过）：385 个不碰构建产物的 Python 用例在云端只有 53 个能当绿算（CI 上合计约 50 s），其余要游戏文件、Windows 或 MSVC 产物；放宽到极限也只能搬走约 200 s，而叫一台机器要 4 分多钟，还各算一次会话用量。
- `tools/check.py` 先构建：`build/` 已按 build.cmd 现在会用的参数配置过（同样的生成器、构建类型、游戏目录，编译缓存也还是那一个）就不再 configure，CMake 文件改了由 ninja 自己重跑 cmake；接着选用例，然后只编 `all`（两个插件、DLL、工具）和**选中用例要跑的 exe**（加上它们 fixture 的 setup、本次改了源码的目标、CMake 改动点名的目标），`--full` 才编 `offline_checks`（全部测试 exe），并发数和测试一样是 gentle 给的核数。实测（2026-12-01，16 核，测量全程别的会话占着 70–99% CPU，数字偏大）：旧流程每次 check 都编 `all` + `offline_checks` 共 1931 步，冷编译 -j4 是 configure 131 s + 编译 777 s；新 worktree 缓存热、改一个 src 文件的首次 check，只编 843 步，构建阶段 303 s（其中 configure 61 s、选用例 52 s、ninja 182 s）。缓存热时命中仍要跑一遍预处理（sccache 按预处理结果算哈希），所以每个对象还要 1–2 s，不是零。再并行跑 ctest、selftest、py_compile 和生成文件的 `--check`。日志在 `build/check-*.log`，失败用例的日志尾部最后打印。它以低于正常的优先级运行（子进程继承），桌面和游戏不卡。并发按机器槽位协调（`pylib/checklock.py`，Windows 具名互斥体，内核等待、不轮询，持有者死掉槽位自动释放）：编译占**构建槽**（全机 2 个），每个正在跑的 ctest / selftest 用例占一个**核槽**（全机 = CPU 核数），所以几个会话同时跑时总并发不超过核数，谁先空出核谁先接着跑，不再整套排队；等槽时打印当前有哪些会话在跑。ctest 和 selftest 不再各开一个进程池，而是进同一个动态任务池（`pylib/testpool.py`）：check.py 从 `ctest --show-only=json-v1` 读出用例（遵守 `DEPENDS` / `FIXTURES_SETUP` / `FIXTURES_REQUIRED` / `ENVIRONMENT` / `WORKING_DIRECTORY` / `SKIP_RETURN_CODE` / `TIMEOUT`；用例带了别的属性就直接判失败，提示去 testpool 里支持它）直接起进程，按上次耗时从长到短派（没有耗时记录的用例按同组最长、再不行按全体均值估），selftest 同时最多 8 个；日志仍是 ctest 的格式。实测（2026-11-27，16 核，机器被别的会话占着 88–100% CPU，数字有噪声；同一份 build，`--full --no-build`）：单会话全套旧版（ctest -j8 与 selftest 8 进程各跑各的、整机一把锁）681 s，新版 548 s；一套 check.py 全套同时再单跑一个 selftest.py：新版两者都在 694 s 内结束（旧版整机一把锁要排队，约 681 + 293 ≈ 974 s）。check.py 被单独杀掉时，它起的 ctest / selftest 等子进程跟着结束（Windows Job Object，`KILL_ON_JOB_CLOSE`），不会留下来占着同一个 build 目录。它的编译用自己的 PDB 服务（`_MSPDBSRV_ENDPOINT_=edf6-check-<pid>`）：全机共用的 mspdbsrv 如果由它拉起，会落在这个 Job 里，check.py 一结束就被杀，别的会话正在编译时会报 PDB 错。
- 同一个 worktree 只跑一套：已有一套在排队或运行时，第二次调用打印「已在排队/运行（pid …）」并以 **exit 3** 立即退出——等前一套的结果，别重复起。前一套刚拿到锁、还没写下 pid（或正在退出）时，提示写的是「还没写下 pid」，同样是 exit 3。
- **本地按改动选测试；CI 跑全套，只在最后合并发版时看一次。** check.py 拿到槽位、编完之后，按本分支改动的**文件**选 ctest / selftest 用例（`tools/test_domains.py` 的 `select_files`）：改动 = 与 `origin/main` 的 merge-base 之后的提交 + 未提交 + 未跟踪（未被 ignore）的文件。某个用例依赖的文件变了才跑它。开头打印每个改动落在哪个域、选中多少、CMake 改动点名了谁。
  - 每个用例的依赖静态算出：Python 用例是它 import 的模块闭包（含函数内 import）、它**执行**的脚本（`subprocess` / `runpy` / `importlib` 等，见 `RUNS`）的闭包、它当文本读的文件（只算文件本身，`~path`，不跟进 import）、import 了但仓库里没有的模块（`?name`，删文件时选中它的 importer）；C++ 用例是它的 exe 实际编译的源文件和头文件（`ninja -t deps` + `build.ninja`，连同链接的 `.lib`，`#target`）。build 里没有 deps 记录的对象（还没编过或已过期），改用它源文件的静态 `#include` 闭包：用该对象的 `-I` 目录，`#if` 的各个分支都算进去。只有遇到宏 include、闭包无法确定时，才退回原生域。src 按子系统分成 `plugin-core` / `-air` / `-hud` / `-net` / `-sound` / `-support` / `-ports` / `-enemy` 几个域，C++ 用例的 label 取它编译的文件所属的域。`tools/selftest.py` 本身的改动按改到的顶层函数选用到它的 selftest 用例。
  - 域表 `DOMAINS` 仍用于：标签（`tests/test_labels.json`、`cmake/test_labels.cmake` 的 ctest `LABELS`）、打印、以及没有精确依赖的部分（列目录、`EVERYTHING`）。列目录（`os.listdir` / `walk` / `glob` 等）的用例算依赖该目录下全部文件；读整个仓库、静态看不出读了什么的用例（`git ls-files` 扫全部源码之类）登记在 `EVERYTHING`，任何改动都选中。列目录的路径是运行时从仓库拼出来、一路没写目录名的（`os.walk(ROOT)`、`os.listdir(eo.FILES)`、只有通配符的 `glob(ROOT + '/**/*.cpp')`、`from os import walk` 后的 `walk(ROOT)`、`os.popen('dir /s ' + ROOT)`、`git ls-files` / `git grep`），`--check` 会找出来：这类用例要么进 `EVERYTHING`，要么在 `SCANNED` 里声明它读哪些文件（读的是临时目录 / 游戏目录就声明为 `()`），否则报错。
  - `CMakeLists.txt`（含 `autoturret/`、`common/` 的）按改到的命令选：`add_test` / `add_executable` / `target_*` / `set_tests_properties` / 测试名列表的 `set()` 等（`CMAKE_NAMED`）只选它点名的用例和目标（以及链接该目标的用例）；注释、空白不选；文件里自己定义的 `function()` / `macro()`：调用按参数里点名的用例 / 目标选，改了定义就选它所有调用点名的用例（调用都没点名才全跑）；编译选项、`if()`、`foreach` 体等看不出影响谁的改动，全跑。
  - 全跑：`cmake/`、`build.cmd`、CI、`.gitattributes` / `.gitignore`、`check.py`、`test_domains.py`、check 自己用的 pylib 模块（`checklock` / `testpool` / `testshard` / `gamedir` / `gamelease`，见 `FULL`）、看不出影响的 CMake 改动、找不到 merge-base、或 `--full`。`common/` 和 `CMakeLists.txt` 不再整体全跑。
  - 生成文件阶段：py_compile、`doc_links_check.py`、标签校验（`test_domains --check`，复用选择时算好的依赖，不再重算）每次都跑；`GENERATED` 里的生成器只在改动碰到它的代码、输入或输出时跑（`--full` 全跑）。
  - 2026-12-10 起平时不跑 check.py（提交、推送、开 PR、合并前都不跑），审查通过就合，不等 CI、不挂着轮询 CI。只在发正式版（推标签前跑 `--full`）和 CI 报红时跑，用来复现和确认修好。
  - 新增 / 改名测试、或改了测试的 import、读的文件、新增目录后，跑 `test_domains.py --write`：新文件先 `git add`（只算 git 跟踪的文件，未跟踪的不进标签），再 configure（`cmake -S . -B build`，让 `build/CTestTestfile.cmake` 有新用例），再跑 `python tools/test_domains.py --write`，然后再 configure 一次让 LABELS 生效，把两个生成文件一起提交；检查在构建机上跑的 worktree 本机没有配置好的 `build/`（本机裸 `cmake -S . -B build` 列不出 ctest 用例，会写出几乎为空的标签），改用 `python tools/remote_check.py --write-labels`：在构建机上按这几步做完，把两个文件拷回本 worktree（新文件不用先 `git add`，快照会带上）；`--check` 在 check.py 的生成文件阶段和 CI 里校验，任何用例没有域都会报错。`--explain <测试名>` 看某个用例为什么属于这些域。
- 快速看单个用例：`ctest --test-dir build -R <名字>`；`cmake --build build --target <x>_check && build\<x>_check.exe`。`python tools/selftest.py` 单独跑也按用例占核槽（与别的会话的 check.py 共享），默认 8 个工作进程、按上次耗时从长到短排，`-j 1` 是串行。
- ctest 用例互不共享输出，可以并行；新用例别写固定的共享路径，也别按墙钟判断时效。ctest 已给每个用例设 `OPENBLAS_NUM_THREADS=1`（`-j` 并行时，numpy 每个进程都开满核会超订）。
- 测试的墙钟由最长的单个用例决定：一个用例超过约 3 分钟就拆分片（`cockpit_build_<I>`（20 片）、`edf5_campaign_lifecycle_<I>` 用 `--shard I/N`，C++ 检查 `hail_glide_<I>` 由 `hail_glide_check --shard I/N` 自己分，`wt_tracked_<I>`（8 片）用 `EDF6_TEST_SHARD`，selftest 的 `spawn_catalog`（8 片）同理）。分片按 `pylib/testshard.py` 用入库的实测耗时表装箱（`--seconds` 顺序跑一遍重写耗时表），不按名字轮转。只验证某一样东西的测试，别顺带走「生成全部载具」的安装路径（patch 掉 `gen.placeable_derived` 之类，那些载具由各自的测试覆盖）。
- 子代理跑长测试：用 `Bash run_in_background` 把输出重定向进日志（如 `python tools/check.py > build/check-run.log 2>&1`），然后直接结束本轮。全局停轮钩子会安静等到命令结束，再把退出码和输出路径交还，中途不叫醒（2026-12-25 用户要求；不改 1 小时缓存，那样更费额度）。不开 `Monitor` 盯日志、不写「还在等」。日志里每 4 分钟一行的 `[heartbeat] …`（`pylib/heartbeat.py`，带进度）只供需要时看进度。几分钟内必然跑完的 `ctest -R` / 单个 `_check.exe` 照常前台跑。
- 写源码守卫用 `pylib/srcscan.py`（`code` / `body` / `calls` / `callers` / `has` / `takes` 等，见 [guards-conversion-1127](../reviews/guards-conversion-1127.md)），不要在守卫里再写一份去注释、截函数体的函数；`'<片段>' in 源码` 改写成 `srcscan.has`（去注释、空白随意）。C++ 要用 Python 那边的数值或名字时，加进 `tools/gen_py_consts.py`，C++ 取 `pyconst::kX`，不要手抄字面量再用 selftest 比对文本。
- 需要游戏文件的 native 审计测试靠缓存变量 `EDF6_NATIVE_DLL` / `EDF6_GAME_DIR`，不设就跳过。
- CI 只有 `.github/workflows/build.yml`（windows-latest）：build → offline_checks + ctest（全套）→ py_compile → 生成文件 `--check`（含 `test_domains.py --check`）→ selftest（全套） → 打安装包。push 到 main 会重建 `nightly` 预发布，并镜像到测试站的 nightly 通道；手动 dispatch 镜像到 `test` 通道；推 `v*` 标签发正式版。

## 实机测试

- 测前备份、测后逐字节还原：`drive.py` / `run_test.py` / `perfrun.py` 已经逐文件做了（带清单，结束后自动放回）。不要整份复制 `Mods/`（约 10 GB）或游戏目录再逐个算 sha256，那样每次测试要写十几 GB，硬盘会卡死。
- `drive.py run` 默认核对两个正式插件。转发到笔记本时，未指定的插件由工具从本工作树临时放置。也可显式加 `--place build/Mods/Plugins/EDF6VehicleCrew.dll=Plugins/EDF6VehicleCrew.dll`，炮塔插件同理。明确要测已装版时用 `--installed`，不要与替换这两个插件的参数混用。
- 游戏排队的细节见 README「实测排队」。
- 笔记本实机测试（`tools/remote_live.py`，用机主自己的 Windows 账户、Steam 和 EDF6）：
  - 接入一台：`kit` 打出准备包，机主解压后双击「双击我.cmd」、点「是」，把窗口里的用户名和编号发回来；`connect 名字 用户名@编号` 记下这台并检查缺什么。笔记本开机自动连回我们的公网入口（反向隧道），那边不开端口；入口配置只在本机 `%APPDATA%\EDF6AllForces\remote-live-tunnel.json`，不进仓库。那边的 EDF6 必须先从 Steam 启动过一次、进到主菜单（Epic 联机组件在这一步安装和更新；没装时游戏报 `ErrorCode: 2_0`，更新失败时桌面弹 Epic 错误窗、游戏一直不启动）。插件用正常安装包在那边装一次。准备脚本会关掉插电时的自动睡眠（待机会断隧道、暂停安装和测试）；机主不想再借时双击同一个包里的「撤销.cmd」，隧道、公钥、SSH 服务和睡眠设置都还原（之后就连不上了，先确认没有中断未 `fetch` 的测试）。安装还要另下 3.5 GB EDF4.1 素材，那边连测试站慢时在本机下好再单路传过去；东西放那边的数据盘，C 盘只留目录链接。
  - 跑：先在 worktree 编译，再照常运行 `python tests/autopilot/drive.py run range 1 60 run.log --shots shots`，入口自己转过去（`pylib/live_place.py`；要指定机器用 `python tools/remote_live.py run --on 名字 脚本 参数`）。命令里写到的本机文件和文件夹会一起带过去，输出路径写相对路径，结果回到 `build/remote-live/<job>/`。断线后用 `fetch <job>` 接回；那边中途重启或注销时，`fetch` 会先把游戏文件还原再按失败收尾。
  - 机主 5 分钟内动过键鼠、在玩别的游戏、用电池时，这台会拒绝并换下一台，都不行就以 76 退出（没跑）；`--anyway` 要先问机主。
  - 机主说这台随便用（自己不用）时，`open 名字` 登记：之后不再查空闲，测试和游戏都按正常优先级跑，游戏窗口显示在那边屏幕最前面，机主看得到在跑什么（仍不抢焦点、仍静音）；各台都有测试在跑时，后来的在本机等着，哪台先空就上哪台（最多 6 小时）；机主要保留的 Mods 类文件夹写进本机配置那台的 `keep`（如 `["MODS1"]`），少一个就当他正在换着玩，不跑；Steam 没开会先静默拉起；性能旧结果存在各台笔记本上，要沿用就用 `--on` 选同一台；`open 名字 off` 取消。
  - 性能只比同一台同一局（`--flip`），用 `--on 名字` 固定机器，不和别的机器比数字。
  - 那是别人的电脑：不放 GitHub、测试站、Sketchfab 的凭据；清硬盘先只读列出占用，机主点头再删，不删游戏原版文件。
- 开关对照（性能 A/B）一次启动做完：`python tools/perfrun.py bench:2000 bench:4000 --flip "ObjectUpdateMT=0;NpcParallelThink=0"`。每个规模先正常进场暖机（A），再在同一局里只改 ini、等插件热重载，按 B / B / A 各采 12 s 再采 8 s 栈（ABBA 让同局里场景的逐渐变化平摊到两边；不重进任务、不重新补满敌人），`summary.md` 末尾给每个阶段的 A/B 均值。只对运行中会重读的开关有效；只在启动时读的键（如 `SceneWorkers`）仍要分两次启动或 `--ab` 两份 DLL。游戏默认以低于正常优先级运行，桌面不卡；check.py 用 IDLE，测量时不抢游戏；整机忙且别的进程占了核的窗口在 summary 里标 `contended`，那一腿的墙钟数不能用（标准 ms 不受影响，见下节）；要原始优先级加 `--normal-priority`。

### 固定性能标准（一次测完就定案）

命令（先编 `perf_ruler` `rip_sampler` `EDF6Autopilot`，插件要用含 `src/perf_standard.cpp` 的版本）：

- 同局 A/B：`python tools/perfrun.py bench:2000 --flip "ObjectUpdateMT=0" --stop "A.step>=0.5"`。`指标>=X` 指 B（`--flip` 那一侧）比 A 至少省 X 标准 ms，`A.指标>=X` 反过来，负数是「最多多花」。指标：`game step ai pre havok object camera draw render`。
- 一局定案多项优化：`python tools/perfrun.py bench:1500 --rotate crowdPose=0.8 --rotate teamWake=0.25 ...`。插件自己在每个模拟步之间轮换（ini `StepAb`，`src/step_ab.h`）：每次只开一项、中间全关，各项一轮轮循环，场景变化对各项影响相同。成本是整个模拟步里游戏线程的 CPU 时间加等工作线程的时间。结果在 `rotation.md`：每项平均节省、95% 区间、对数、停止线和 过 / 不过 / 不明确；忙碌暂停碰到的段连同它所在的对一起剔除，后面的轮次补上。`uncounted` 是墙钟里没算进成本的部分，它在开和关之间差得多就说明有等待漏计。`sound` 的开销大半在步末之后、每帧一次，另计一段（`stepab::FrameWork`），停止线按「整步节省 + 帧内节省折到每步」判。敌人数没保持住、按键没执行、运行失败的局不算数。新项的接法写在 `src/step_ab.h` 开头。
- 单个版本的上限：`--stop "game<=6.25"`。
- 两份 DLL：各测一局，再 `python tools/perf_standard.py compare ID_A ID_B --stop "pre>=0.3"`。已有的局重新判：`perf_standard.py judge 输出目录 --stop ...`；查结果：`list` / `show ID`。
- 同一 DLL、AutoTurret、场景、ini、标尺测过就直接打印旧结果，不开游戏；要重跑写 `--again "原因"`。结果在 `%APPDATA%\EDF6AllForces\perf-results.jsonl`，标准状态在同目录 `ruler-standard.json`（首次自动建立，换 CPU 或标尺版本自动重建）。键按本次真正生效的 ini 算（全局、场景 `ini=`、D3DCalls 模式，同键后者为准），在拿到租约、挂好安装之后才算。`--out` 指向非空目录会拒绝。
- 不算数的段：敌人数没保持住、按键没执行、出错、整局运行失败。单个版本不出结论，A/B 整对剔除，剩下不够就是 UNCLEAR，报告写原因。渲染线程没采到（周期为 0 或没有自己的标尺读数）时 render / process 不出数、停止线判 UNCLEAR，游戏线程各项照常。
- 只在启动时读的键（`tools/perfrun.py` 的 `FIXED`，如 `LivePerf`、`D3DCalls`、`SceneWorkers`）不能用 `--flip`，要分开启动再比较。`combined_bench --step` 在同一任务内切换，启动时或进入任务时才生效的键都不能用。

怎么算：

- 计量：`PerfProbe=1` 时插件每秒写一行 `PERF STD`，各阶段用线程周期计。被抢占、排队的时间不算进去，墙钟只列在表里参考。
- 标尺：一段固定工作在游戏线程和渲染线程自己身上每 100 ms 跑一次（总共约一个核的 1.5%，内存很挤时约 2.5%），所以同核、同频率、同一个超线程邻居。四个读数：`clock` 只看频率；`core` 加上同核争用；`l3` 看三级缓存被挤掉多少；`dram` 看内存。
- 标准 ms = 线程 CPU ms ÷ 系数。一个阶段落在「全是计算」（跟 `core`）和「全在等内存」（跟 `dram`）之间，具体在哪不知道，所以用中点出数，区间取中点和两端的并集：内存不挤时三者几乎相同，区间很窄；只有内存变贵时区间自动变宽。`dram` 超过 1.2 倍后再往小的方向放宽，因为大块复制比标尺还贵。`l3` 跳动太大，只显示不参与。
- 剔除：只看标尺，不看成本。一秒里标尺偏离本段中位数（`core` 12%、`dram` 25%）或超出试过的范围就剔掉；一对 A、B 遇到的负载不同则整对剔掉。
- 区间：相邻的 A、B 段配成一对，取每对的差，学生 t 95%，再按相邻样本的相关放大。顺序是 AB BA，场景的稳定漂移在均值里抵消，留在宽度里。
- 停止线整个在区间外才判 PASS / FAIL，压线是 UNCLEAR。单个版本对固定上限、以及跨局比较，另加 10% 的跨局误差（`CROSS_RUN`）。

忙碌自动暂停（`tools/busy_gate.py`，`perfrun` / `combined_bench` / `combat_bench` 共用；开局前不等）：

| 触发 | 暂停 | 恢复 |
|---|---|---|
| 别的进程占核（空闲优先级的不算，如 `gentle.py` 的编译） | 总核数 85%，持续 3 秒 | 低于 75%，持续 4 秒 |
| 系统可提交内存 | 低于 2500 MB，2 秒 | 高于 3500 MB，5 秒 |
| 别的进程占显卡 3D / 计算引擎 | 70%，4 秒 | 低于 50%，4 秒 |
| 可提交内存低于 1000 MB，2 秒 | 正常退出游戏，保留已采数据，报告写原因 | 不恢复 |

- 停止线只涉及游戏线程时不看显卡，因为显卡忙不改变游戏线程的 CPU 时间。视频编码引擎不算。
- `--flip`：暂停落在哪一对里，那一对 A、B 整对重采，之前的对保留。所以两边秒数总是相等，也总是紧挨着；钢铁洪流这类越打越重的场景，等待期间的变化不会算到某一边。重采扔掉的时间也计入 `--busy-wait`，忽忙忽闲也不会拖过上限。
- 单个版本：已采的秒保留，时钟停走，恢复后接着采满。恢复后的秒是战局更晚的时刻，报告会注明。墙钟报表、`combined_bench` 的 90 / 160 / 170 帧预算只用干净时间最长的那一段，截到负载开始为止。
- 暂停时不降低游戏负载：降帧率上限只减少绘制，模拟步数不变，场景照样往前走，还要多改一次 ini；暂停菜单能不能冻结场景没有实测过。

误差（2026-12-31，9800X3D，测时别的程序已占 14 到 15 个核；`python tools/perf_ruler_trial.py drift`，假游戏，各阶段里最差的一个相对第一种状态的漂移）：

| 状态 | 墙钟 | 线程 CPU | 标准 ms | 整步标准 ms | 超出给出区间 |
|---|---|---|---|---|---|
| 另加 6 个计算线程（两次） | 54% / 29% | 13% / 3% | 11% / 6% | -1% / +2% | 1.5% / 0% |
| 另加 2 个线程狂读写内存 | 109% | 82% | 34% | +9% | 0% |
| 另加 6 个线程狂读写内存（两次） | 309% / 596% | 171% / 235% | 94% / 141% | +14% / +26% | 0% / 0% |

内存被占满时标准 ms 仍会漂，主要是大块复制（假游戏的 camera 段）；这时区间也跟着变宽，跨局和绝对值多半判 UNCLEAR，同局 A/B 仍可用。同局试验（61 秒，每段 5 秒，负载随机来去）：B 的 pre 故意多做约 0.32 标准 ms，测得 0.28，区间 0.15 到 0.42，没改的六项（ai havok object camera draw render）区间都含 0。

判 UNCLEAR 的情形：停止线落在区间里；剔除后不足 4 对（单个版本不足 8 秒）；等待用完上限；内存将尽提前退出；内存带宽一直很挤又要跨局比较；DLL 没有 `PERF STD` 行，或标尺版本与本机 `perf_ruler` 不同。

## 打分享包（用户要求时才打，合并后不自动打）

- 等这次 main 推送的 CI 跑完、`nightly` 换成该 commit 的安装器后，复制上一版的 `.work/recommend-<sha7>/`，改 sha / 日期 / 更新说明，再打包。流程见 `D:\APP\edf6-share\CLAUDE.md` 与 `make_share.py`。
- 打包用的源码 worktree 放 `D:\APP\edf6-wt-<MMDD>-share`（detached 在该 main commit 上）。CI 拿不到的模型（`twin_tank` / `drill_tank` / `sazabi` / `dreadnought`，即 `tools/build_release.py` 的 `RELEASE_MODELS` 里没入库的那些）要从 `D:\APP\edf6-models` 补进包。`RELEASE_MODELS` 新增没入库的文件夹时，同步改 `run_export.py` 的 `EXTERNAL_MODELS`。
- 分两个 zip 发（用户 2026-10-25 要求）：`run_export.py` 打出推荐包目录后，在 `D:\APP\edf6-share` 里跑 `python -B make_share.py split <推荐包目录>`，拆成两个包：
  - `…-主包.zip`：Coop、安装器、`models-required.json`，不含模型和 edf41；
  - `EDF6全军出击-模型包-<版本>.zip`：`RELEASE_MODELS` 的全部模型、`edf41/` EDF4.1 素材包（4.1 地图 / 音效 / 语音 / 字幕，用户 2026-10-27 要求归入模型包）、`models/MODELS.json`。
- 模型包版本是 `pylib/modelpack.py` 对 `PARTS`（models、edf41）算的内容哈希。两部分都没变时版本同名、沿用旧的模型包，只发主包；主包说明里写明需要哪个版本的模型包。
- 带 `models-required.json` 的安装器在 `install` 时，发现 `models/` / `edf41/` 不是要求的版本或不完整，就拒绝安装并说明原因。CI 的 nightly zip 没有这个文件，不受影响。拆完用 `make_share.py verify` 复核两个包互补。
- 回报 zip 路径、sha256 和校验结果。

## 版本

- DLL 经 `src/version.h.in` 读取 `project(VERSION)`。AutoTurret 有自己的 `VERSION`（`autoturret/CMakeLists.txt`）。CI 用 `build_release.py --expect` 校验标签和 `project(VERSION)` 一致。

## EDF6Coop

- 仓库 `hajisensai/edf-coop-stable`，本机在 `D:\APP\edf6_directnet`，提供 `EDF6CoopGetMemberAttributeApi`。
- 房间协议 2 的前缀 / 档位从本插件导出的 `EDF6AF_RoomPrefix` / `EDF6AF_RoomProfile` 读取。2.6.x 只认旧前缀；2.7.0 遇到没有这些导出的旧版全军出击，仍按旧前缀工作。
- EDFModLoader 按文件名加载，EDF6Coop 先于本插件加载。不开游戏的联机测试在 Coop 仓库的 `multislot/tests/gamenet`。
