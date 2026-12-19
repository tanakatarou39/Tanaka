# 上流への追従

Mesa と Dolphin は上流（Mesa main、Dolphin master）に追従する。ただしビルドは常に
`scripts/mesa_pin.env` に書いたコミットで行い、確かめてから進める（壊れた上流をそのまま使わない）。

## Mesa

- 取り先: 上流 main を定期的に取り込み、freedreno の KGSL 層と Adreno 8xx の対応を載せた公開フォーク
  （`MESA_GIT_URL` / `MESA_GIT_BRANCH`）。上流の gitlab に届かない環境でも取れる。
  そのフォークが最後に取り込んだ上流のコミットを `MESA_UPSTREAM_COMMIT` に書いておく。
- こちらの変更は `mesa-overlay/`（フロントエンドとターゲット、Mesa 本体は書き換えない）と、
  小さな修正 `mesa-patches/*.patch`（上流に入ったら消す）。
- 進め方:
  1. `MESA_COMMIT` を新しいコミットにして `scripts/fetch_mesa.sh <dir>`
  2. `scripts/build_emugallium.sh`（PC）と `scripts/build_emugallium_android.sh`（Android）
  3. API が変わっていたら `mesa-overlay/` を直す（よくあるのは関数の引数や名前の変更）
  4. `tests/` の roundtrip・triangle、Dolphin の `scripts/compare_backends_dff.sh` で画面一致
  5. 速さは `scripts/bench_dff.sh` で前の値と比べ、`validation/result.md` に残す

## Dolphin

- `DOLPHIN_COMMIT` を master の新しいコミットにして `scripts/build_dolphin.sh`。
  差し込み（`dolphin-overlay/` と `scripts/apply_dolphin_overlay.sh` の文字列置換）が当たらなければ直す。
- `scripts/build_dolphin.sh` は自分で clone したフォルダーだけを扱う（目印 `.git/dolphin-gallium-managed`）。
  ほかの作業が入った Dolphin のチェックアウトには触らない。

## 必要な道具の版（Mesa main）

- meson 1.7 以上
- iris（Intel）には `mesa_clc` が要る: LLVM・clang の開発用ファイル、SPIRV-LLVM-Translator、SPIRV-Tools
