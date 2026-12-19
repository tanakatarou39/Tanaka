# 検証結果

## 検証#1 の結果（2026-12-19、PC セッションからチャンネル経由で受け取った要約）

ログ全文はまだこちらに届いていない。以下は PC セッションの報告をチャンネル側がまとめたもの。

- **GPU:** Intel i7-11800H の内蔵 GPU（UHD, TGL GT1）と NVIDIA RTX A3000。AMD GPU は無いので
  radeonsi は試せなかった。代わりに Intel の Gallium ドライバー **iris** で確認した。
- **ビルド:** Mesa 25.2.8 は LLVM 22.1.8 でビルド。LLVM 23 では apt の SPIRV-LLVM Translator 22.1 と
  ABI が合わず `mesa_clc` が落ちた。さらに Mesa の `clc_helpers.cpp` に 2 か所の手直し
  （UNUSED マクロの衝突回避、GetResourcesPath）が必要だった。iris は `mesa_clc` を使うため。
- **見つかった不具合:** `emug_device.c` のハードウェア探索で、採用した装置の枠を NULL にしたあと
  配列全体を `pipe_loader_release` していたため、iris の画面を作った直後に落ちていた。
  → 修正済み（コミット 6545119、共有フォルダー側では 5941554）。
- **三角形テスト:** llvmpipe / softpipe / iris すべて合格、基準画像と画素一致。
  - iris: 約 0.10 µs/draw（送信のみ）
  - llvmpipe: 約 0.45 µs/draw
- **zink:** `zink_compiler.c:2231 get_bo_var` で var=NULL の segfault。PC 側で調査中。
  こちらの見立て: emugallium は UBO を明示的なオフセット読み出しに下げたあと UBO 変数を消しているが、
  zink は UBO 変数が残っていることを前提にしている。zink 対応は優先度低（比較対象としては使う）。

## 検証#2 の結果（2026-12-19、コミット 16811dd、PC セッションの報告をチャンネル経由で受け取った要約）

- **ビルド:** Dolphin は 308 秒で通った。足りなかったパッケージは libxi-dev, libudev-dev, libevdev-dev（オーナーが入れた）。
- **画面:** Gallium は iris（'Mesa Intel(R) UHD Graphics (TGL GT1)'）で動いたが、ダンプ画面が全面黒
  （PSNR 12.19 dB、全画素が違う）。Vulkan（ANV、intel_icd.json）は正しい画面。
- **速度（gx_draws2000、thread_cpu_ms_per_frame を 3 回、wall はおおよその中央値）:**

| バックエンド / ドライバー | thread CPU ms/frame | wall ms/frame |
|---|---|---|
| Gallium / iris（※画面が黒なので参考外） | 3.29 / 3.36 / 3.36 | 3.4 |
| Vulkan / ANV | 3.67 / 3.95 / 3.81 | 5.5 |
| OpenGL / iris | 4.30 / 4.08 / 4.01 | 4.1 |
| OpenGL / zink | 4.44 / 8.29 / 4.88 | 4.9 |
| Vulkan / NVIDIA（参考、1 回） | 4.59 | 6.3 |

  Gallium の数字は描画が実際には何も書いていなかったので、比較には使えない。CPU ガバナーは powersave。
- **bench_dff.sh:** summary.txt が実行ごとに上書きされ最後の 1 行しか残らなかった → 追記式にして
  BENCH_LABEL を足した（2c3462b）。

## 検証#2b の結果（2026-12-19、コミット 530827e）

- **roundtrip（iris）:** 1 クリア PASS、2 転送 PASS、3 描画先テクスチャの読み込み FAIL（4096/4096 画素が
  クリア色のまま）、4 転送したテクスチャの読み込み FAIL（同じ）。llvmpipe は 4 つとも PASS。
- **Dolphin の記録（iris）:** 最初の読み戻しは llvmpipe と同じ値、2 回目以降は 00000000
  （llvmpipe は 1a1a1aff）。描画呼び出しは出ているのに何も書かれていない。
- **原因:** 頂点要素の並べ方。brw は VS が読む入力だけを場所順に詰めて読み、iris は頂点番号の要素を
  「要素数」番目に置く。こちらは場所ごとの穴埋め要素を作っていたため、頂点番号も属性もずれた所から
  読まれ、三角形がつぶれていた。2c3462b で st/mesa と同じく詰めて並べるよう直した。

## 検証#2c の結果（2026-12-19、コミット 3c1f52c）

- **roundtrip（iris）:** 4/4 PASS。
- **画面:** gx_triangle、gx_draws100 とも Vulkan（ANV）と一致（bad_pixels 0）。
  Gallium は 'Mesa Intel(R) UHD Graphics (TGL GT1)'、software=0、io_intrinsics=0。
- **速度（gx_draws2000、12 秒 × 3 回、CPU ガバナー powersave）:**

| バックエンド / ドライバー | thread CPU ms/frame | fps | wall ms/frame |
|---|---|---|---|
| Gallium / iris | 3.70 / 3.38 / 3.69 | 268.9 / 294.7 / 268.5 | 3.72 / 3.39 / 3.72 |
| Vulkan / ANV | 3.96 / 3.60 / 3.57 | 174.3 / 189.3 / 203.7 | 5.74 / 5.28 / 4.91 |
| OpenGL / iris | 4.28 / 4.01 / 3.96 | 233.3 / 248.8 / 252.4 | 4.29 / 4.02 / 3.96 |
| OpenGL / zink | 4.09 / 4.09 / 4.29 | 244.1 / 244.2 / 232.6 | 4.10 / 4.09 / 4.30 |
| Vulkan / NVIDIA（参考、1 回） | 3.57 | 207.0 | 4.83 |

- **読み方:** エミュレーションのスレッドの CPU 時間は Gallium と Vulkan でほぼ同じ（中央値 3.69 対 3.60）。
  フレームの速さ（fps）は Gallium が約 1.4 倍（中央値 268.9 対 189.3）。Vulkan は CPU 時間より
  経過時間が 1.3〜1.8 ms 長く、どこかで GPU を待っている。Gallium は CPU 時間と経過時間がほぼ同じ。
  目標の「Vulkan や zink を CPU 時間で大きく上回る」には、まだ届いていない。

## クラウドでの内訳調査（2026-12-19、llvmpipe、gx_draws2000）

- **Null バックエンド（描画しない）:** 約 2.3 ms/フレーム。Dolphin の共通部分（FIFO の解釈、頂点の変換、
  シェーダーの識別子、定数の計算、XFB の CPU 変換）だけでこれだけかかる。どのバックエンドでも削れない部分。
- **Gallium（llvmpipe）のエミュレーションスレッド:** llvmpipe 自身の処理（定数を毎描画で複製する等）が大半で、
  iris の参考にはならない。ただし共通して効く点が 1 つ見えた:
  - VS の定数ブロックは 4112 バイトあり、Dolphin は行列が 1 つ変わるだけで全体を送り直す。
    gx_draws2000 では描画ごとに変わるので、1 フレーム約 8 MB の複製になる（Vulkan バックエンドも同じ）。
- `scripts/profile_dff.sh`（perf で記録し、いちばん忙しいスレッドの内訳を出す）を足した。

## 検証#2d の結果（2026-12-19、コミット e53adfe、perf_event_paranoid=1、ガバナー powersave）

- **床（Null、gx_draws2000）:** thread CPU 1.87 / 1.97 / 1.93 ms、fps 533.5 / 506.5 / 516.3。
  → 非スレッドの Gallium（3.69）では約 1.76 ms、Vulkan（3.60）では約 1.67 ms がバックエンドとドライバーの取り分。
- **iris のスレッド化（EMUG_THREADED=1）:** gx_draws100 は一致（bad_pixels 0）。
  thread CPU 2.31 / 2.43 / 2.44、process CPU 3.39 / 3.56 / 3.63、fps 430.5 / 409.2 / 408.6。
  エミュレーションのスレッドは約 1.3 ms 軽くなり fps は約 1.5 倍、プロセス全体の CPU はほぼ同じ。
- **perf（非スレッド、FIFO スレッドが 97%）:** libemugallium.so が 38%。上位は
  iris_upload_dirty_render_state 7.1%、iris_set_constant_buffer 6.5%、pipe_resource_reference 2.6%、
  iris_use_pinned_bo 1.5%、u_upload_alloc 1.2%、iris_emit_buffer_barrier_for 1.2%。
  Vulkan は libvulkan_intel.so が 30%（シンボルなし）、StateTracker::SetPipeline 3.3%。
- **対策（47a533e）:** 頂点・インデックス・定数を、常時マップしたリングバッファに Dolphin が直接書く。
  同じバッファを結び続け、描画ごとには位置だけを渡す（u_upload_alloc と参照の出し入れ、余分な複製をなくす）。
  変わらないパイプライン・頂点要素・定数範囲の結び直しも省く。EMUG_STREAMS=0 で前の方式に戻せる。
  クラウドでは 3 つの記録とも Vulkan と一致（gx_draws2000 は 60 フレーム目、リングが何周もした後）。
