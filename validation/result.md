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
