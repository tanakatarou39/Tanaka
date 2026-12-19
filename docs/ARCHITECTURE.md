# Dolphin Gallium3D ネイティブバックエンド 設計資料

最終更新: 2026-12-18（初版）
対象: Dolphin `f581ec5f`（2026-12-18 時点の master）、Mesa **25.2.8**（固定）

---

## 0. 結論（先に要点）

1. **作れる見込みは高い。** このクラウド環境（GPUなし）で、Mesaのllvmpipe/softpipe上に、OpenGLもVulkanも通さずGalliumを直接叩く試作ライブラリ（`libemugallium.so`）を作り、SPIR-V経由のシェーダーで三角形を描画・読み戻し・画素検証まで通した。llvmpipeとsoftpipeの出力は1画素も違わない。
2. **リンク方法は「Mesaツリー内に専用フロントエンドを置く」一択に近い。** Galliumの関数はインストール済みMesaから外部公開されておらず、APIもリリースごとに変わる。lavapipeや旧Gallium Nineと同じく、固定したMesaツリーの中に小さなフロントエンド（`emugallium`）を置き、Galliumドライバーごと1つの共有ライブラリに静的リンクする。Dolphinは `include/emugallium.h`（C、Mesaヘッダー不要）だけを見る。
3. **AMD の GFX9（Vega 内蔵 GPU など）は相性が良い。** ネイティブGalliumドライバーはradeonsi。radeonsiはGFX9では標準でACOコンパイラを使うので、Vulkan（RADV）とシェーダーコンパイラが同じになり、コンパイル速度で不利にならない。実際の検証機は Intel 内蔵 GPU（iris / ANV）になった（STATUS.md）。
4. **性能は「OpenGLよりは速くなる余地が明確、Vulkanに勝てるかは測るまで不明」。** 理由は §6。遅かった場合も原因を測定値付きで報告する方針で進める。
5. **Androidは現状ほぼ不可能。** 市販AndroidのGPUカーネルドライバー（Adreno=KGSL、Mali=kbase）に対応するGalliumドライバーがMesa 25.2.8に無い（§7）。
6. **Gallium Nineは前例であると同時に警告でもある。** Mesa 25.1で非推奨、25.2.0で削除された。Mesa内部APIに依存するフロントエンドは、追従し続ける人がいないと消える。

---

## 1. 全体構成

```
Dolphin（そのまま再利用）
  VideoCommon: GXエミュレーション, VertexLoader, TextureCache, EFB/XFB,
               ShaderGen（Vulkan向けGLSLを生成）, Spirv.cpp（glslangでSPIR-V化）
        │  AbstractGfx / AbstractTexture / AbstractPipeline ... の実装
        ▼
Dolphin: Source/Core/VideoBackends/Gallium/   ← 新規（C++）
        │  emugallium.h の関数を呼ぶだけ（Mesaヘッダーは一切include しない）
        ▼
libemugallium.so（Mesa 25.2.8 ツリー内でビルド）   ← 新規
  frontends/emugallium:  デバイス・リソース・CSO・描画コマンド
                         SPIR-V → NIR（spirv_to_nir）→ ドライバー向けNIR
  + Galliumドライバー（radeonsi / iris / llvmpipe / softpipe ...）静的リンク
  + pipe-loader / winsys
        │
        ▼
カーネル DRM（amdgpu など）
```

OpenGL（st/mesa）もVulkanランタイムも経由しない。radeonsiは pipe_context を直接受け取る。

### 1.1 なぜ Dolphin から Mesa 内部へ直接リンクしないか

- Galliumのドライバーとpipe-loaderは、Mesaのmesonビルドの中でだけ作られる**静的ライブラリ**（`libgallium.a`, `libradeonsi.a` など）で、インストールされたMesa（`libgallium-25.x.so`）は内部関数を外に出していない。
- Gallium APIは頻繁に変わる。実例（25.2.8で確認）:
  - `pipe_framebuffer_state.cbufs` が `pipe_surface *` の配列から `pipe_surface` の値埋め込みに変わった
  - `set_vertex_buffers` の引数が `(count, buffers)` だけになり、参照カウントの持ち方が変わった
  - 頂点ストライドが `pipe_vertex_buffer` から `pipe_vertex_element.src_stride` へ移った
- そこで「変化を吸収する層」をMesa側に1つだけ置く。Mesaを上げる時に直す場所は `emugallium` の中だけになり、Dolphin側は再ビルド不要。

この形は Mesa 内の既存例と同じ:
- **lavapipe**（Vulkan on Gallium）: `frontends/lavapipe` + `targets/lavapipe` → `libvulkan_lvp.so`
- **teflon**: `frontends/teflon` + `targets/teflon` → `libteflon.so`
- **Gallium Nine**（削除済み）: `d3dadapter9.so` を Wine 側が読み込む形だった

### 1.2 Mesaのバージョン固定

- 固定値は `scripts/mesa_pin.env`（`MESA_VERSION=25.2.8`, タグ `mesa-25.2.8`）。
- `scripts/apply_overlay.sh` は Mesa の `VERSION` が一致しないと止まる。
- Mesaを上げる時は「固定値の変更＋emugalliumの修正」を1コミットにし、`docs/STATUS.md` に記録する。
- このクラウド環境は gitlab.freedesktop.org と archive.mesa3d.org に接続できなかったため、Ubuntu 24.04 の `mesa_25.2.8.orig.tar.xz`（公式リリースの元tarball）を使った。sha256は `mesa_pin.env` に記載。検証機では `scripts/fetch_mesa.sh` が公式gitタグを取りに行く。

---

## 2. emugallium API の考え方

- **C言語・不透明ハンドル・Galliumの粒度**（テクスチャ、バッファ、シェーダー、パイプライン、描画コマンド）。Dolphin専用の概念（EFB、TEVなど）は入れない。→ 将来 NDS/3DS/Switch エミュレーターでも同じライブラリを使える（要件 2「共通部分の分離」）。
- 呼び出しは pipe_context への直接の関数呼び出し。コマンドの記録やマーシャリングはしない（余計なCPUコストを足さない）。
- 規約は **Vulkan と同じ**（左上原点、NDCのyは下向き、深度0〜1）。Galliumはもともとこの規約で、DolphinのVulkanバックエンドの規約とも一致するので、OpenGLバックエンド流の上下反転が要らない。
- バージョン番号 `EMUG_API_VERSION`。互換が壊れる変更で上げる。

試作（API v1）で実装済み: デバイス作成、RGBA8レンダーターゲット、読み戻し、頂点/ユニフォームバッファ、SPIR-Vシェーダー、頂点レイアウト、クリア、描画、flush/待機。

---

## 3. シェーダー経路

```
Dolphin ShaderGen（APIType::Vulkan のGLSL）
  → VideoCommon/Spirv.cpp（glslang、既存）→ SPIR-V
  → emug_shader_create_spirv
       spirv_to_nir（Vulkan環境）
       Vulkanランタイムと同じ後処理（関数インライン化、変数初期化の展開など）
       (set, binding) → Galliumのスロットへ置き換え
       UBO/SSBOアクセスを load_ubo(index, offset) へ
       入出力に driver_location を割り当て
       ドライバーがIO intrinsicsを要求する場合（radeonsi, zink）は nir_lower_io_passes
       screen->finalize_nir
  → create_vs_state / create_fs_state（PIPE_SHADER_IR_NIR）
```

- DolphinのMetalバックエンドが既に「GLSL→SPIR-V→別形式」を通しているので、ShaderGen側の改造は要らない見込み。
- **ドライバーごとに受け取れるNIRの形が違う。** 25.2.8 では radeonsi と zink だけが「IOをintrinsicsに下げたNIR」を要求し、他（llvmpipe, iris, freedreno, panfrost …）は変数のままのIOを受け取る。st/mesa（`st_nir_finish_builtin_nir`）はこの差を吸収している。この部分は公式に文書化された契約ではないので、**実GPUで最初に確かめるべき最大の技術リスク**。radeonsi側の経路はコードは入れたが、GPUが無いので未検証。

### 3.1 リソースのスロット対応（DolphinのVulkanレイアウトから）

| Dolphin（Vulkan） | Gallium | 状態 |
|---|---|---|
| set0 binding0..3 UBO（PS, VS, カスタム, GS） | constant buffer 1..4 | 試作はbindingのみで判定（set未考慮） |
| set1 binding0..7 結合サンプラー | sampler view / sampler 0..7 | 未実装 |
| set1 binding8 テクセルバッファ（ユーティリティ） | バッファのsampler view 8 | 未実装 |
| set2 binding0..1 SSBO（bbox など） | shader buffer 0..1 | 未実装 |
| compute set0 binding0 / 1..8 / 9..10 / 11..18 | const buf / sampler / buffer view / image | 未実装 |

パイプラインレイアウト（Standard / Uber / Utility / Compute）ごとに対応表を持たせ、SPIR-V→NIR時に適用する。

### 3.2 シェーダーのキャッシュと非同期コンパイル

- Dolphin側: 既存のUIDキャッシュとSPIR-Vバイナリ（`bSupportsShaderBinaries`）をそのまま使える。
- ドライバー側: radeonsiは自前のディスクキャッシュを持つ。
- 非同期: DolphinのAsyncShaderCompilerのワーカースレッドごとに「コンパイル専用のpipe_context」を作り、そこで作ったCSOを描画用コンテキストで使う想定（GLの共有コンテキストと同じ使い方で、radeonsiは対応しているはず）。**要検証。**

---

## 4. Dolphin 側の差し込み口

新規ディレクトリ `Source/Core/VideoBackends/Gallium/` に、既存バックエンド（Vulkan / Metal / Null）と同じ構成で置く。

| ファイル（予定） | 役割 |
|---|---|
| `VideoBackend.cpp` | `VideoBackendBase` 実装。`InitBackendInfo` で対応機能フラグを設定 |
| `GalliumGfx.cpp` | `AbstractGfx`: パイプライン設定、描画、クリア、表示 |
| `GalliumTexture.cpp` | `AbstractTexture` / `AbstractStagingTexture` / `AbstractFramebuffer` |
| `GalliumShader.cpp` / `GalliumPipeline.cpp` | `AbstractShader`（SPIR-V保持）、`AbstractPipeline`（CSO一式） |
| `GalliumVertexManager.cpp` | `VertexManagerBase`: ストリームバッファ（リングバッファ）でアップロード |
| `GalliumPerfQuery.cpp`, `GalliumBoundingBox.cpp` | オクルージョンクエリ、bbox（SSBO） |

既存ファイルの変更は3か所程度に抑える（`VideoBackends/CMakeLists.txt`、`VideoCommon/VideoBackendBase.cpp` の登録、CMakeの `ENABLE_GALLIUM` オプション）。これで上流Dolphinへの追従（rebase）が軽くなる。

- **最初は機能フラグを絞る。** ジオメトリシェーダー、bbox、論理演算、デュアルソースブレンド、GPUテクスチャデコードなどは `false` で始めれば、VideoCommonが代替経路を使う。実装した順に `true` にしていく。
- **画面表示（Present）。** emugalliumはウィンドウシステムを持たない。
  1. 検証用: ヘッドレス（表示なし、フレームを読み戻して画像保存）。FIFO Player の自動比較はこれで足りる。
  2. デスクトップ表示: 最終フレームを dmabuf で書き出し（`resource_get_handle`）、小さなEGLかVulkanのプレゼンターで1回コピーして表示。描画そのものはGalliumのまま、表示だけ既存APIを使う。

### 4.1 Dolphin 上流の方針について

Dolphin リポジトリの `AGENTS.md` には「AIエージェントからのプルリクエストは受け付けない」「エミュレート対象機の挙動に関わる変更をAIエージェントがしてはならない」と書かれている。このバックエンドは個人フォークで開発し、上流へ送る前提にはしない。描画バックエンドはGXの挙動そのものではないが、GXエミュレーション部分には手を入れない方針（要件どおり）を守る。

---

## 5. ビルドの進め方（差分ビルド）

| 対象 | 方法 | このクラウドでの実測（4コア） |
|---|---|---|
| libemugallium（llvmpipe+softpipe） | meson + ninja + ccache、ターゲット指定ビルド | 初回 約1分（577ステップ） |
| libemugallium（+radeonsi） | 同上 | 初回 約2.5分（974ステップ、一部ccache命中） |
| emugallium の1ファイル修正後 | ninja の差分 | **約3秒** |
| 単体テスト（triangle） | 普通のcc 1回 | 1秒未満 |
| Dolphin（NoGUI, Qtなし） | CMake + ninja + ccache | 全体約6.5分、.cpp 1つ約4秒、よく使うヘッダー変更で約67秒（4コア） |

- Mesaは最初に1回ビルドすれば、以後は emugallium の数ファイルだけ再コンパイルされる。
- Dolphinとlibemugalliumは別々にビルドできる（APIヘッダーが変わらない限り、Mesa側の修正でDolphinの再ビルドは不要）。
- Dolphinはまず NoGUI（`dolphin-emu-nogui`）で開発する。Qtを省けるので軽い。FIFO Player は NoGUI でも `.dff` を直接起動できる（`-e file.dff`、Boot.cpp が `.dff` を FIFO Player に回す）。

---

## 6. 性能の見込みと、出ないリスク（正直な評価）

### 6.1 比較対象を正確に言うと

AMD の環境（radeonsi）では:

| Dolphinの設定 | 実際の経路 |
|---|---|
| OpenGL | Dolphin → GL API → st/mesa（状態検証・変換）→ **radeonsi**（Gallium） |
| Vulkan | Dolphin → Vulkan API → **RADV**（Galliumではない別ドライバー） |
| 新バックエンド | Dolphin → emugallium → **radeonsi**（Gallium） |

### 6.2 速くなりそうな所

- OpenGLに対して: st/mesa の層（GLの状態検証、状態の変換、VAO/VBO処理）が丸ごと無くなる。描画コール数が多くCPUが詰まる場面で効く可能性が高い。Gallium NineがWine経由のD3D9で効果を出したのと同じ種類の削減。
- GalliumのCSO（状態オブジェクト）はDolphinの「パイプライン設定」と相性が良く、事前に作っておけば描画時はポインタを渡すだけ。
- radeonsiの `u_threaded_context`（`EMUG_THREADED=1`）で、ドライバー処理を別スレッドに逃がせる。st/mesa も使っている仕組みなので、OpenGLとの比較を公平にするため両方測る。

### 6.3 出ないかもしれない理由

- **Vulkan（RADV）はもともと薄い。** DolphinのVulkanバックエンドも十分最適化されている。Galliumが上回る保証はない。むしろ同等が現実的な期待値。
- **GPUが詰まっている場面では差が出ない。** 4750Gの内蔵GPU（Vega 8）は高解像度でGPU側が先に限界になりやすい。CPU側の差を見るには、内部解像度を1xにしてCPUが詰まる場面を選ぶ必要がある。
- **Gallium/radeonsiのGL向け最適化を自分で再現する必要がある。** st/mesa がやっている「頂点バッファのアップロード方法」「定数バッファの更新方法」などを素朴に書くと、OpenGLより遅くなる可能性がある。
- **デバッグ手段が少ない。** RenderDoc は生のGalliumを扱えない。`GALLIUM_TRACE`、`GALLIUM_DDEBUG`、`AMD_DEBUG`、NIRダンプなどで調べることになり、不具合調査に時間がかかる。
- **保守コスト。** Mesaを上げるたびに emugallium の修正が要る。Gallium Nine が Mesa 25.2 で削除された事実は、このコストが現実的なリスクであることを示している。

### 6.4 試作での参考値（ソフトウェアドライバー、性能比較ではない）

| 項目 | llvmpipe | softpipe |
|---|---|---|
| デバイス作成 | 約25 ms | 約19 ms |
| シェーダー2本（SPIR-V→NIR→CSO） | 0.35 ms | 0.9 ms |
| 初回描画（llvmpipeはJIT込み） | 約28 ms | 約1.5 ms |
| 小さな描画2万回の発行（UBO切替込み） | 0.45 µs/回 | 3.65 µs/回 |

これはCPUで描画するドライバーなので、GPUでの性能の予測には使えない。測定方法と記録形式が動くことの確認。

---

## 7. Android 対応の見込み

- 市販Android端末のGPUカーネルドライバーは、Adreno なら KGSL、Mali なら Arm の kbase。
- Mesa 25.2.8 の Gallium ドライバーの対応状況:
  - freedreno（Adreno用Gallium）: カーネルは `msm` と `virtio` のみ。KGSL対応は Vulkan の Turnip だけ。`meson.options` には「GalliumのKGSL対応は計画中/作業中」とある。
  - panfrost（Mali用Gallium）: `panfrost` / `panthor`（メインラインLinuxのカーネルドライバー）のみ。kbase には非対応。
- つまり **市販端末では使えるハードウェアGalliumドライバーが無い。** llvmpipe（CPU描画）は遅すぎて意味がない。zink は Gallium on Vulkan なので目的と矛盾する。
- 現実的な選択肢: (a) メインラインLinuxを入れた端末（postmarketOS など）でのみ試す、(b) freedreno の KGSL 対応が入るのを待つ。マイルストーン12は「保留」とするのが妥当。

---

## 8. ROMを使わない検証

| 手段 | 用途 | 状態 |
|---|---|---|
| `tests/triangle` | Gallium単体の初期化・SPIR-V・描画・読み戻し・画素検証・発行コスト | 動作（llvmpipe/softpipe） |
| `scripts/compare_images.py` | 2枚の画像の差（不一致画素数、最大差、PSNR）、差分画像 | 動作 |
| 自作描画テスト（追加予定） | テクスチャ、ブレンド、深度、ステンシル、MRTを1機能ずつ | 予定 |
| Dolphin FIFO Player（NoGUI, ヘッドレス） | GXのコマンド列を再生し、OpenGL/Vulkan/Gallium のフレームを比較 | 予定 |
| 公開 .dff / Homebrew .dol | 実際のゲームに近い負荷 | 利用条件の確認後 |

- FIFOログは、自作または公開Homebrew（利用条件を確認したもの）をDolphinで動かして自分で録るのが一番きれい。Dolphinプロジェクトの FifoCI のログは市販ゲーム由来なので、使う前に条件を確認する。
- フレーム保存は Dolphin の `DumpFramesAsImages` 設定（`GFX.Settings.DumpFramesAsImages`）を使い、各バックエンドの同じフレーム番号を `compare_images.py` で比較する。
- 性能計測は VSync オフ、速度制限なし（エミュレーション速度 無制限）で行い、FPSの上限で差が隠れないようにする。

---

## 9. マイルストーンと現在地

| # | 内容 | 状態 |
|---|---|---|
| 1 | Dolphin / Mesa の構造調査 | **完了**（本資料） |
| 2 | Gallium単体でのGPU初期化 | **llvmpipe/softpipeで完了**、radeonsiは実機待ち |
| 3 | 三角形描画 | **llvmpipe/softpipeで完了**、radeonsiは実機待ち |
| 4 | GLSL・SPIR-V から NIR | **UBOと頂点入力まで完了**。テクスチャ/SSBO/radeonsi向けIOは未 |
| 5 | AbstractGfx との接続 | 次 |
| 6 | FIFO Player での基本描画 | |
| 7 | テクスチャ・TEV・深度・ブレンド | |
| 8 | EFB・XFB・テクスチャキャッシュ | |
| 9 | 既存バックエンドとの描画比較 | 比較スクリプトは用意済み |
| 10 | CPU/GPUボトルネック分析 | |
| 11 | 最適化 | |
| 12 | Android | 保留（§7） |
| 13 | 共通ライブラリ整理 | emugallium をその形で始めている |

### 次の一手

1. **実機で radeonsi の三角形を通す**（`validation/request.md` の検証 #1）。radeonsi が我々のNIRを受け取るかどうかがここで分かる。最大のリスクを最初に潰す。
2. テクスチャとサンプラー、深度、ブレンドを emugallium に足し、それぞれ単体テストを作る。
3. Dolphin に `VideoBackends/Gallium` の骨組みを作り、NoGUI＋ヘッドレスで FIFO Player が1フレーム描けるところまで進める。
