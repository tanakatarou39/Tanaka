# 検証結果

## 検証A1（Android、2026-12-19）

- 1 回目: NDK ビルドで `xf86drm.h` がない。Mesa は `-Dallow-fallback-for=libdrm` がないと libdrm の wrap を使わない → スクリプトを修正。
- 2 回目: ビルド通過（NDK の `android/sync.h` は sync_merge だけなので libsync.h を修正、のちに `mesa-patches/0003`）。
  端末（Adreno、Android 15）で kgsl・softpipe とも `emug_device_create` で失敗。Mesa のエラーは logcat に出ていて見えていなかった。
- 3 回目（`mesa-patches/0003`: KGSL を DRM の調べ方から外す、null winsys を残す）: 端末（Adreno、Android 11）で
  **softpipe 合格**（roundtrip 4/4、triangle 5/5、初期化 47.7 ms、最初のフレーム 10.23 ms、20000 draws で 34.28 µs/draw）。
  kgsl は `invalid param id: 13`（FD_UCHE_TRAP_BASE、原因ではない）のあと Segmentation fault。4 回目で backtrace を取る。
- 4 回目: 同じ端末（Adreno 506、Android 11）。softpipe 合格（33.34 µs/draw）。kgsl の backtrace は
  `fd5_screen_init → ir3_screen_init → ir3_compiler_create → ir3_disk_cache_init → build_id_length`。
  build id のないライブラリで NULL を読んでいた（世代に関係しない）→ `--build-id=sha1` でリンクし、`mesa-patches/0005` で安全側に。
- 5 回目: Adreno 830（Android 15）。kgsl の segfault は解消、`unsupported GPU id 0x1ac2 / chip id 0x44050001` で停止。
  Mesa 25.2.8 には a8xx の定義・処理がない（a8xx は版を上げて対応）。softpipe 合格（初期化 24.2 ms、1.95 µs/draw）。
- 6 回目: **Adreno 650（Android 11）で kgsl 合格**。roundtrip 4/4、triangle 5/5（初期化 5.8 ms、最初のフレーム 13.80 ms）、
  20000 draws の発行 25.0 ms（1.25 µs/draw）、完了まで 48.2 ms。kgsl と softpipe の画像は一致（最大差 1、PSNR 83.14 dB）。
  警告 `os_same_file_description ... (Function not implemented)` が出るが動作には影響なし。

## 上流追従（2026-12-19、クラウド）

- Mesa 27.0.0-devel（上流 main 2026-11-29 ＋ Adreno 向け公開フォーク）と Dolphin master 2026-12-19 に移行。
  emugallium は API の変更（シェーダー段の型、clear・set_constant_buffer・spirv_to_nir・finalize_nir の引数など）を直した。
- llvmpipe / softpipe: roundtrip 4/4、triangle 合格（25.2.8 のときの画像と完全一致）。
- Dolphin: gx_triangle・gx_draws100・gx_draws2000（60 フレーム目）が Vulkan と画素一致（llvmpipe）、softpipe も最大差 1。

## 検証U1（上流追従後、2026-12-19、PC と Android）

- 版: Mesa c49a0725（27.0.0-devel）、Dolphin 2a1bcd932f。PC の meson 1.12.1。
- PC のビルドで 2 件止まった（PC 側で回避）: 既定の LLVM 23.1 と SPIRV-LLVM-Translator 22.1 が合わない（LLVM 22 を指定して通過、
  → `LLVM_CONFIG` を足した）。Android は `-Dopengl=false` だと libnir が空の版になりリンク失敗（→ `mesa-patches/0002`）。
- **PC（iris）:** roundtrip 4/4。gx_triangle・gx_draws100・gx_draws2000 すべて画素一致（最大差 0）。
  gx_draws2000 12 秒×3 回: Gallium 264〜281 fps（CPU 3.56〜3.79 ms）、Vulkan 180〜197 fps（3.49〜3.93 ms）、
  Gallium スレッド化 392〜432 fps（3.26〜3.55 ms）。
- **Adreno 650（Android 11）:** kgsl roundtrip 4/4、triangle 5/5、1.59 µs/draw、softpipe と画像一致（PSNR 83.14 dB）。
- **Adreno 830（Android 15）:** GPU は認識（`Adreno (TM) 830`）。clear と転送は合格、描画を伴うテストは何も描かれない
  （エラーも crash もない、sysmem でも同じ）。softpipe は合格。→ 検証U2 で切り分け。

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

## 検証#2e の結果（2026-12-19、コミット e4e359b、ガバナー powersave）

- **画面:** roundtrip 4/4 PASS。gx_triangle、gx_draws100、gx_draws2000（60 フレーム目）すべて一致。
- **速さ（gx_draws2000、process CPU | thread CPU | wall | fps）:**

| 条件 | process CPU | thread CPU | fps |
|---|---|---|---|
| Gallium リング | 3.84 / 3.77 / 4.08 | 3.82 / 3.75 / 4.06 | 260.8 / 265.5 / 245.2 |
| Gallium 前の方式（EMUG_STREAMS=0） | 4.15 / 3.61 / 6.59 | 4.12 / 3.59 / 6.52 | 240.9 / 277.4 / 151.5（3 回目は外れ値） |
| Gallium リング + スレッド化 | 3.95 / 3.92 / 3.83 | 2.85 / 2.84 / 2.79 | 349.5 / 349.8 / 354.9 |
| Vulkan / ANV | 3.60 / 3.49 / 3.54 | 3.57 / 3.46 / 3.51 | 206.3 / 210.3 / 205.7 |

- **読み方:** リング化だけでは CPU 時間は誤差の範囲。スレッド化した場合は #2d（2.43 ms）より悪化した。
  リングの空きを知るためのフェンスを毎フレーム取っており、スレッド化ではそのたびにドライバーのスレッドを待つため。
- **perf（リング、非スレッド）:** iris_upload_dirty_render_state 7.0%、iris_set_constant_buffer 6.9% は残った。
- **原因（クラウドで計数）:** gx_draws2000 は描画ごとに VS の行列（約 4 KB のブロック）と PS の定数
  （ブレンドの切り替えに伴う値）が本当に変わる。Dolphin は描画ごとに新しい定数を渡す必要があり、
  Gallium の定数バッファ（UBO）ではそれが毎回 set_constant_buffer になる。iris はそのたびに
  定数の押し込みとバインディング表を作り直す。Vulkan では動的オフセットで済み、ANV の負担が小さい。
- **対策（b2d0240）:** フェンスをやめ、リングを使い切ったら新しいバッファに替える（古いものはドライバーが
  GPU の使用後に解放）。同じ段・同じ番号に前回と同じ中身の定数は結び直さない（実際のゲーム向け。
  このテストでは中身が毎回変わるので効かない）。

## 検証#2f の結果（2026-12-19、コミット 004f7a0、ガバナー powersave）

- **画面:** gx_draws2000 の 60 フレーム目は、スレッド化あり・なしとも一致。
  （同じフォルダーに上書きされていたので、条件ごとに別フォルダーにした）
- **速さ（process CPU | thread CPU | fps）:**
  - Gallium: 4.02 / 3.83 / 3.87 | 3.99 / 3.81 / 3.85 | 249.2 / 261.4 / 258.7
  - Gallium スレッド化: 3.95 / 3.80 / 3.65 | 2.86 / 2.73 / 2.62 | 348.7 / 365.6 / 380.3
  - Vulkan: 4.08 / 3.89 / 3.85 | 4.05 / 3.86 / 3.82 | 172.1 / 180.3 / 181.4
- スレッド化の fps は #2e より 5〜7% 上がった。プロセス全体の CPU は Gallium と Vulkan で同じくらい。

## 定数のレコード化（コミット cbab5b7、クラウドで画面一致）

- VS と PS の定数を「レコード」の並んだストレージバッファに書き、バッファは 1 回だけ結ぶ。
  描画ごとには何番目のレコードかだけを渡す（gl_BaseInstance、PS へは flat の varying）。
- シェーダーの書き換えは libemugallium の NIR 段で行う（load_ubo → load_ssbo）。GLSL を文字列で
  書き換える案は、定数名がほかの構造体のメンバー名と衝突したので捨てた。
- 定数が変わらない描画どうしは同じ番号のまま。iris には描画パラメーター（8 バイト）の更新だけが届く。
- softpipe は gl_BaseInstance を持たないので従来の方式のまま。EMUG_UNIFORM_INDEX=0 で無効にできる。

## 検証#2g の結果（2026-12-19、コミット f980dc0、ガバナー powersave）

- **画面:** roundtrip 4/4 PASS。gx_triangle、gx_draws100、gx_draws2000（60 フレーム目、スレッド化あり・なし）すべて一致。
  ログで `uniform_index=true` を確認。定数レコードは 3,466,000 回書かれ、同じ中身で省けたのは 0 回。
- **速さ（process CPU | thread CPU | fps）:**

| 条件 | process CPU | thread CPU | fps |
|---|---|---|---|
| Gallium 定数レコード | 3.52 / 3.42 / 3.33 | 3.50 / 3.41 / 3.31 | 284.0 / 292.4 / 301.2 |
| Gallium 従来の定数（EMUG_UNIFORM_INDEX=0） | 3.67 / 3.80 / 3.74 | 3.65 / 3.77 / 3.72 | 272.6 / 264.1 / 267.7 |
| Gallium 定数レコード + スレッド化 | 3.15 / 3.83 / 3.83 | 2.45 / 2.95 / 2.91 | 406.5 / 335.9 / 341.3 |
| Vulkan / ANV | 3.84 / 3.65 / 3.57 | 3.81 / 3.62 / 3.54 | 195.2 / 202.6 / 207.5 |

- **読み方:** 定数レコードで、エミュレーションのスレッドの CPU 時間が初めて Vulkan を下回った（中央値 3.41 対 3.62、約 6% 少ない）。
  fps は 1.4 倍。iris_set_constant_buffer は上位から消えた。
- **perf:** 代わりに libc（memcpy と思われる）が 8.8% → 22.4% に増えた。定数レコードの書き込み（5.6 KB）に加えて、
  「前回と同じか」を調べる比較と、その比較用の写しを毎回作っていたため。省けた回数は 0 回だったので、
  比較をやめて Dolphin の dirty フラグを信じるようにした（EMUG_UNIFORM_COMPARE=1 で戻せる）。
