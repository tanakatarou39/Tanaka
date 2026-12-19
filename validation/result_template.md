# 検証#N の結果（YYYY-MM-DD）

- 対象コミット:
- 実行したマシン（ホスト名）:
- 環境情報: `validation/results/<commit>/<host>/triangle/env.txt`
- Mesa: 25.2.8（`scripts/mesa_pin.env` と一致したか: はい / いいえ）

## 手順ごとの結果

| 手順 | 結果 | ログ |
|---|---|---|
| 0. 事前確認 | 足りなかったもの / オーナーの判断 | |
| 1. Mesa ビルド | 成功 / 失敗（所要時間） | `validation/logs/...` |
| 2. テストビルド | | |
| 2. 三角形実行 | | `validation/results/...` |

## 三角形テスト

| driver | thr | 合否 | 実際のドライバー | init_ms | first_frame_ms | us/draw |
|---|---|---|---|---|---|---|
| hw | 0 | | | | | |
| hw | 1 | | | | | |
| llvmpipe | 0 | | | | | |
| llvmpipe | 1 | | | | | |
| softpipe | 0 | | | | | |
| softpipe | 1 | | | | | |

画像比較（compare.txt の要点）:

## エラー（あれば、要点と全文ログの場所）

## 気づいたこと（直していない）
