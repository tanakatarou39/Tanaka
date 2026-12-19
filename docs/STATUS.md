# 現在の状況（2026-12-19）

## できたこと

- **Mesa と Dolphin は上流に追従**（2026-12-19 から）。固定するのは上流のコミットで、
  定期的に進める（手順は `docs/UPSTREAM.md`、今の値は `scripts/mesa_pin.env`）。
  Mesa は 27.0.0-devel（上流 main 2026-11-29 ＋ Adreno 向けの公開フォーク: KGSL と 8xx 対応）、
  Dolphin は master 2026-12-19。それより前の結果は Mesa 25.2.8 と Dolphin 2026-12-18 のもの。
  Mesa 本体は書き換えず、`mesa-overlay/` を `scripts/apply_overlay.sh` で差し込む方式。
- **emugallium（Mesa 内の小さなフロントエンド）**: `libemugallium.so` を作り、外へ出すのは
  `include/emugallium.h` の `emug_*` 関数だけ（nm で確認済み）。
- **SPIR-V → NIR → Gallium** の経路で、Vulkan 用 GLSL から作った SPIR-V の三角形を描画。
  - llvmpipe: 合格（5点の色チェック全部、スレッドあり・なしとも）
  - softpipe: 合格。llvmpipe と画像が完全一致（差のある画素 0）
  - radeonsi を含めたビルド: 通る（GPUがないのでクラウドでは実行できない）
- **ビルドの測定（クラウド 4コア）**
  | 対象 | 初回 | 1ファイル変更後 |
  |---|---|---|
  | Mesa 最小構成（llvmpipe,softpipe）+ emugallium | 577ステップ 55秒 | 約3秒 |
  | Mesa に radeonsi を追加 | 974ステップ 124秒 | 約20秒（リンク込み） |
  | Dolphin NoGUI 全体 | 1260ステップ 約6.5分（ccacheが一部効いた可能性あり） | .cppなら約4秒、VideoConfig.h なら97ファイル約67秒 |
- **検証の道具**: `scripts/run_triangle.sh`（実行・計測・画像保存）、`scripts/compare_images.py`
  （PPM/PNG の比較、PSNR）、`scripts/collect_env.sh`（環境記録）、検証依頼 `validation/request.md`。

- **Dolphin の Gallium バックエンド（2026-12-19）**
  - `dolphin-overlay/` と `scripts/apply_dolphin_overlay.sh` で Dolphin に `VideoBackends/Gallium` を足す。
    CMake は `-DENABLE_GALLIUM=ON -DEMUGALLIUM_INCLUDE_DIR=... -DEMUGALLIUM_LIBRARY=...`。
  - テクスチャ、フレームバッファ、シェーダー（Dolphin の Vulkan 用 GLSL → SPIR-V → NIR）、
    パイプライン、頂点・インデックス・定数の転送、サンプラー、クリア、読み戻しを実装。
  - libemugallium の API を v2 に拡張（`include/emugallium.h`）。
- **ゲームを使わない描画テスト**: `tests/dff/make_gx_triangle.py` が、GX のレジスターを手で書いた
  FIFO ログ（.dff）を作る。Dolphin の FIFO Player で再生でき、EFB→XFB コピーまで通る。
  - Vulkan バックエンド（lavapipe）と Gallium バックエンド（llvmpipe / softpipe）で、
    ダンプした画面が **完全一致**（差のある画素 0）。`scripts/compare_backends_dff.sh` で再現できる。

- **実機（検証#1、2026-12-19）**: 検証機は Intel UHD（TGL GT1）+ NVIDIA RTX A3000。
  iris で三角形テストが合格（画素一致、約 0.10 µs/draw）。詳細は `validation/result.md`。
- **実機（検証#2 / #2b）**: Dolphin は iris で動いたが画面が全面黒。原因は頂点要素の並べ方
  （Intel のコンパイラーは VS が読む入力だけを詰めて並べる前提）で、2c3462b で修正。
  検証#2 の速度の数字のうち Gallium の分は描画が空だったので使えない。検証#2c で測り直す。

- **Android 版（2026-12-19、端末ではまだ未確認）**: 設計は ARCHITECTURE.md §7。
  - Mesa に KGSL 経路の freedreno（`mesa-patches/0001`、出典はパッチの先頭に記載）と、
    NDK だけでビルドするための小さな修正（`mesa-patches/0002`）を当てる。PC 版のビルドで回帰なし。
  - `emug_device_create2`: Android では `/dev/kgsl-3d0` を先に試し、だめなら DRM、最後に softpipe。
  - Dolphin 側は `dlopen` で読み込む形（`EmugLoader.c`）。クラウドで、リンクしない Dolphin が
    実行時に読み込んで描画し、Vulkan と画素一致（gx_draws100、gx_draws2000）。
  - Android では設定値をシステムプロパティで渡せる（§7.7）。
  - NDK ビルドと端末での実行は検証A1（`validation/request.md`）で PC から行う。softpipe は端末で合格。
    kgsl はシェーダーキャッシュの準備で落ちていたのを直した（`mesa-patches/0005`、build id 付きでリンク）。
  - Adreno 830 などの a8xx は Mesa 25.2.8 に定義も処理もないので、Mesa の版を上げて対応する
    （参考になる構成は Mesa 26.2 系）。版上げは PC 版の検証もやり直すので、6xx/7xx で KGSL の描画を確かめてから。
  - 対象の GPU は Adreno 6xx/7xx（freedreno の fd6 経路）。5xx は手元の端末で「動くか」までは見るが、
    Dolphin が使う機能（描画パラメーターなど）が足りない可能性が高いので、5xx だけのための修正はしない。

## 目標と、それに合わせた計測

オーナーの目標は「Gallium 直結で、Vulkan や zink を大幅に上回る性能」。これを確かめるには、同じ GPU で
次の 4 つを同じ FIFO ログで比べるのが公平になる。Intel 内蔵 GPU はすべてそろうので、これを主な舞台にする。

| 経路 | Dolphin のバックエンド | ドライバー |
|---|---|---|
| Gallium 直結 | Gallium | iris |
| Vulkan | Vulkan | ANV |
| OpenGL（Gallium 上） | OpenGL | iris（st/mesa） |
| OpenGL on zink | OpenGL | zink → ANV |

測るもの: 1 フレームあたりの CPU 時間（ビデオスレッド）、描画呼び出し数、総フレーム時間。
GPU 側が律速になる重いシーンでは差が縮むので、CPU 律速（描画呼び出しが多い）シーンを中心にする。
今の Gallium バックエンドは読み戻しが同期で、頂点データも 1 回余分にコピーしているので、
計測の前にこの 2 つを直す。差が出なかった場合も、そのまま記録する。

### 計測の仕組み（2026-12-19）と、クラウドでの試し値

- `DOLPHIN_PERF_LOG=1` で、どのバックエンドでも 1 フレームごとの経過時間・エミュレーションスレッドの
  CPU 時間・プロセス全体の CPU 時間を記録し、終了時に `perf-summary` を出す（最初の 2 秒は除外）。
- `tests/dff/make_gx_triangle.py --draws 2000 --pipelines 4` で、1 フレームに描画 2000 回
  （毎回行列を読み込み、4 種類のブレンド状態を切り替え）の合成ログを作る。`scripts/bench_dff.sh` で比較。
- クラウド（GPU なし）での試し値。**ソフトウェア描画どうしで、Mesa と LLVM の版も違うので、
  性能の結論には使えない。** 計測の仕組みが動くことの確認として残す。

| バックエンド / ドライバー | fps | プロセス CPU ms/フレーム |
|---|---|---|
| Gallium / llvmpipe（Mesa 25.2.8, LLVM 18） | 61〜67 | 23〜25 |
| Vulkan / lavapipe（Ubuntu の Mesa, LLVM 20） | 24〜25 | 48〜50 |
| OpenGL | クラウドでは headless で起動できず | — |

## まだ試していないこと・分かっていない危険

- Dolphin 本体を本物の GPU で動かしたことはまだない（三角形テストのみ iris で合格）。
- radeonsi と zink は「入出力を intrinsic に下げた NIR」を受け取る。その分岐（`nir_lower_io_passes`）は
  zink でしか通っておらず、zink は別の理由（UBO 変数を消している）で落ちる。radeonsi は試せる機械がない。
- Mesa 25.2.8 で iris を含めるには `mesa_clc` が要り、LLVM と SPIRV-LLVM Translator の版を合わせる必要がある（PC では LLVM 22.1.8 と小さな手直し 2 か所）。
- リソースのスロット対応は今は「binding 番号だけ」を見ていて descriptor set を区別しない。
  Dolphin の Vulkan レイアウトに合わせるときに直す（ARCHITECTURE.md §3.1）。
- Dolphin 側でまだ無いもの: 画面（ウィンドウ）への表示、ジオメトリーシェーダー、
  デュアルソースブレンド、論理演算、バウンディングボックス、パレット変換と GPU テクスチャデコード、
  シェーダーの非同期コンパイル、オクルージョンクエリ、MSAA。どれも「未対応」と申告して
  Dolphin 側の代替処理に任せている。
- 読み戻し（EFB コピー、フレームダンプ）は今は GPU を待つ同期処理。速度を見るのはこれを直してから。
- テストは合成した三角形 1 種類だけ。テクスチャ、深度、ブレンドを使う FIFO ログはこれから。
- 性能の比較はまだ。ソフトウェアドライバーの数字は性能の比較には使えない。

## 次の一手

1. 計測の仕組み: 描画呼び出しの多い合成 FIFO ログと、1 秒ごとのフレーム数・CPU 時間のログ。
2. 頂点データの余分なコピーと同期読み戻しをなくす。
3. 検証#2c 済み: iris で画面一致。CPU 時間は Vulkan とほぼ同じ、fps は約 1.4 倍。検証#2d で床（Null）は 1.93 ms、スレッド化でエミュレーションのスレッドは 2.43 ms。
4. リングバッファ化（47a533e）で iris の状態更新と定数の再送りを減らした。検証#2e で効果を測る。
4. 合成 FIFO ログを増やす（テクスチャ、深度テスト、ブレンド、EFB からテクスチャへのコピー）。
5. 画面への表示（DRM/KMS か Wayland）。

## Dolphin 上流の方針について

Dolphin のリポジトリ（`AGENTS.md`）には「AIエージェントからのプルリクエストは受け付けない」
「AIエージェントはゲーム機の動作に関わる変更をしない」とある。この作業はフォーク内での個人開発として進め、
上流へ出す予定はない。GX の動作そのものには触らず、描画バックエンド（ホストGPUへの出力）だけを作る。
