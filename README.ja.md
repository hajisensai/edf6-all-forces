# EDF6 全軍出撃（All Forces）

[English](README.md) · **日本語** · [简体中文](README.zh-CN.md)

Steam 版『地球防衛軍6』用の MOD です。NPC が本当の意味で戦闘に参加します。自分でビークルに乗り込み、ヘリや戦闘機を飛ばし、砲手席で射撃します。プレイヤーはいつでも好きな座席を代われるほか、マップを開いて RTS のように部隊を指揮できます。

**[インストーラーをダウンロード](https://edf6.fushi.moe/download/installer.exe)** · [ダウンロードページ（ZIP、オンライン用パック）](https://edf6.fushi.moe/download) · [GitHub（予備）](https://github.com/hajisensai/edf6-all-forces/releases/latest) · [マニュアル（中国語）](docs/manual/README.md)

## できること

- **NPC 乗員**：プレイヤーが降りると、近くの NPC が空いたビークルを引き継いで戦い続けます。プレイヤーが乗ると席を譲ります。
- **航空戦力**：NPC が戦闘機、攻撃機、ガンシップ、ヘリ、ヘリキャリア（空中母艦）を操縦します。大半はプレイヤーも操縦できます。
- **マップ指揮**：`M` で戦場全体を表示し、分隊やビークルを範囲選択して、移動、集中攻撃、搭乗、防衛などを命令できます。pt を使って支援も要請できます。
- **新しいビークル**：カチューシャ、自走榴弾砲、ドリル戦車、四連装バルカン対空車、サザビー、全長 500 m のドレッドノートなど。
- **既存ビークルの改良**：対空車両と KG7 Bohr は自動で照準します。戦車の副砲は NPC の砲手が操作します。プロテウスとニクスは操作を作り直しました。
- **過去作の要素**：EDF5 のキャンペーン（本編と DLC 2 本）と、EDF6 にない EDF5 / EDF4.1 の武器。
- **視点と画面表示**：徒歩での一人称視点、War Thunder 風の砲塔カメラ、高い位置からのカメラ、ビークルの状態表示、ダメージ統計。

ゲーム内の表示はゲームの言語設定に従います（日本語、英語、簡体字中国語、繁体字中国語）。

一部の機能はオフラインでの検査だけで、ゲーム内での検証がまだ十分ではありません。該当する項目はマニュアルに明記しています。

## インストール

Steam 版 EDF6 が必要です。先にゲームフォルダーへ [EDFModLoader](https://github.com/BlueAmulet/EDFModLoader) を入れてください。Python は不要です。

1. ゲームを終了し、[インストーラー](https://edf6.fushi.moe/download/installer.exe)を起動して「全軍出撃を今すぐインストール」を押します。
2. 完了するまで待ちます。ビークルのモデル、武器テーブル、マップはお使いのゲームファイルから生成するため、初回は時間がかかります。次回以降の更新では、変更された部分だけを作り直します。
3. いつもどおり Steam からゲームを起動します。

EDF5 のキャンペーンを有効にする場合、PC に EDF4.1 がなければ、約 3.5 GB の素材を追加でダウンロードします。システムドライブに 8 GB の空きを用意してください。

- **更新**：ゲームを終了し、新しいインストーラーを起動します。設定は引き継がれます。
- **アンインストール**：インストーラーで「全軍出撃をアンインストール」を選びます。
- **一時的に MOD なしで遊ぶ**：ゲームフォルダーの `原版启动.cmd`（「バニラ起動」の意味）をダブルクリックします。MOD なしと MOD ありのセーブデータは別々です。

各オプションの詳細は[インストールマニュアル（中国語）](docs/manual/install.md)にあります。

## 主な操作

下表はキーボードとマウスの操作を基本とし、ゲームパッドのボタンは併記しています。OBJ279 を運転するときは運転席に座り、左スティックを前に倒してください。

| キー | 動作 |
|---|---|
| `M`（パッド `Back`） | マップを開き、NPC の指揮や支援要請を行う |
| `Q` | 敵や地点をマークする。長押しで解除 |
| `U` | 分隊の隊形を切り替える |
| `V` | 一人称視点 |
| `F` | ビークル内で席を移る |
| `C`（押し続ける） | ビークル搭乗中に自由に見回す |
| `L` | ビークルの高い位置からのカメラ |
| `F2`（パッド `L3+R3`） | 基地やオンラインルームで装備画面を開く |

キーボードの割り当ては、ゲーム本体のキー設定の末尾にある「プラグイン：…」の各ページで変更できます。その他の設定は `Mods/Plugins/EDF6VehicleCrew.ini` にあります。説明は中国語で、ほとんどの変更は保存の約 1 秒後に反映されます。

## オンライン

ルームの全員が、この MOD とオンライン用プラグイン [EDF6Coop](https://github.com/hajisensai/edf-coop-stable) の**同じバージョン**を入れている必要があります。バージョンが違うと入室できません。全員が[ダウンロードページ](https://edf6.fushi.moe/download)のオンライン用パックを使うのが最も簡単です。

## 困ったときは

- **機能が動かない**：インストーラーで「インストール状態を確認」を実行してください。プラグインは現行の Steam 版 `EDF.dll` だけに対応しているため、ゲームの更新後に無効になることがあります。その場合はログに `REFUSED` の行が出ます。
- **問題を報告する**：インストーラーの「問題を報告」を使うと、ログとバージョンが添付されます。[Issue](https://github.com/hajisensai/edf6-all-forces/issues) でも受け付けています。
- **ほかの一人称視点 MOD と併用する**：先に[既知の制限（中国語）](docs/manual/camera.md)を確認してください。

## ソースからのビルド

Windows、Visual Studio の C++ ツールチェーン（CMake と Ninja を含む）、Python 3.12、Rust stable（x64 MSVC）が必要です。

```bat
build.cmd
python tools\installer.py install
```

1 つ目のコマンドは 2 つのプラグインをビルドし、`build/Mods/Plugins/` に出力します。2 つ目はそれをゲームにインストールします。インストール処理だけを検証する場合は `python tools/selftest.py` を実行します。

| フォルダー | 内容 |
|---|---|
| `src/` | メインプラグイン `EDF6VehicleCrew` |
| `autoturret/` | 自動照準プラグイン `EDF6AutoTurret`（[説明（英語）](autoturret/README.md)） |
| `common/`、`native/` | 2 つのプラグインの共用ライブラリ、インストーラー用のネイティブ高速化ライブラリ |
| `tools/`、`pylib/` | インストーラー、アセット生成ツール、オフライン検査、共用 Python ライブラリ |
| `edf5campaign/`、`edf5port/`、`edf41port/` | 過去作のキャンペーンと武器の移植データ |
| `models/`、`assets/`、`data/`、`worldmap/`、`i18n/` | モデル、効果音、データ一覧、ワールドマップ、翻訳 |
| `tests/`、`guards/`、`testrange/`、`sim/` | テスト、ソース検査、ゲーム内テスト場、バランスのシミュレーション |
| `testhub/` | テストサイト [edf6.fushi.moe](https://edf6.fushi.moe) |
| `docs/` | [ドキュメント一覧（中国語）](docs/README.md)：マニュアル、リバースエンジニアリングのメモ、計画、フィードバック |

コードを変更する前に、[CLAUDE.md](CLAUDE.md) の規約と[ソースガイド](docs/manual/source-map.md)を読んでください（どちらも中国語）。

## ライセンスと謝辞

本プロジェクトのソースコードは [GNU General Public License バージョン 3 またはそれ以降（GPL-3.0-or-later）](LICENSE) で公開しています（Copyright (C) 2026 hajisensai）。`autoturret/` も同じです（[autoturret/LICENSE](autoturret/LICENSE)）。使用、改変、再配布は自由ですが、改変版やビルド済みファイルを配布する場合は、完全なソースコードを同じく GPL で公開する必要があります。本プロジェクトは一切の保証を提供しません。2026-12-16 より前に公開したバージョンは MIT ライセンスで、公開済みのコピーには引き続き MIT が適用されます。GPL の対象は、本プロジェクトの作者が書いたコードとドキュメントだけです。以下の第三者コンテンツにはそれぞれのライセンスが適用され、著作権は各権利者に帰属します。

| 内容 | 場所 | ライセンス |
|---|---|---|
| EDFModLoader のプラグインインターフェース `PluginAPI.h` | `third_party/EDFModLoader/` | MIT |
| Recast（ナビゲーションメッシュ） | `third_party/recastnavigation/` | zlib |
| EDF6 WeaponLimit v1.0（AnonymousHello。武器記録の上限を広げる手法を書き直して移植。元のコードは含まない） | `third_party/EDF6WeaponLimit/LICENSE` | MIT |
| edf6-cpk（Root.cpk の読み込み） | `pylib/LICENSE.edf6-cpk` | Unlicense（パブリックドメイン） |
| EDF6 SHKT Editor（Ktaro。Python に移植） | `pylib/LICENSE.edf6-shkt-editor` | MIT |
| EfsBufferPool（Ktaro） | `pylib/LICENSE.EfsBufferPool` | MIT |
| エアレイダーのビークル / 砲台モデル（Sketchfab） | 各 `models/<フォルダー>/LICENSE.txt` | CC BY 4.0 など。作者とリンクは各ファイルを参照 |
| コックピットのモデルと写真テクスチャ（Sketchfab、Poly Pizza、Wikimedia Commons） | `models/cockpits/CREDITS_*.txt` | CC BY / CC BY-SA / CC0 / パブリックドメイン。個別の内訳は各ファイルを参照 |
| インストーラーに同梱する Python ライブラリ | 配布パッケージ内の `THIRD-PARTY-NOTICES.txt`（`tools/build_release.py` が生成） | 各ライブラリのライセンス |

インストール時に生成され、リポジトリには含まれないモデル素材（FlightGear の C-130、GPL v2 など）は、元のライセンスに従って使用しています。出典は対応するドキュメントと生成スクリプトに記載しています。

『地球防衛軍』（EARTH DEFENSE FORCE）シリーズの名称、ゲームプログラム、ゲームアセットの権利は、D3 PUBLISHER と SANDLOT に帰属します。本プロジェクトは非公式のファンメイド MOD で、両社とは関係がなく、承認も受けていません。このリポジトリはゲーム本体のファイルを配布しません。動作には、ご自身で購入した正規のゲーム（Steam 版）が必要です。`edf5port/`、`edf41port/` などの移植フォルダーに含まれる原作由来の内容は GPL の対象外で、著作権は元の権利者に帰属します。

EDF4.1 の全オフラインミッションをクリアし、詳しい英語の問題報告をまとめてくださった inbeida さんに感謝します。
