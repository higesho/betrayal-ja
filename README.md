# ベトレイアル シリーズ 日本語化プロジェクト

ベトレイアル（Betrayal at Krondor / Betrayal in Antara）と続編 Return to Krondor を日本語で遊べるようにする、非公式のファンメイド日本語化プロジェクトです。
Steam で販売されている「Betrayal Collection」と「Return to Krondor」に対応しています。
開発元・販売元とは関係ありません。

- サイト（作品の紹介・入れ方）: https://higesho.github.io/betrayal-ja/
- ダウンロード: [リリース](https://github.com/higesho/betrayal-ja/releases)

## 作品一覧

| 作品 | 状態 | ダウンロード |
|---|---|---|
| [ベトレイアル・アット・クロンドール](https://higesho.github.io/betrayal-ja/krondor/)（Betrayal at Krondor） | 公開中 | [BetrayalKrondor_JP.zip](https://github.com/higesho/betrayal-ja/releases/tag/krondor-v1.0) |
| [ベトレイアル・イン・アンタラ](https://higesho.github.io/betrayal-ja/antara/)（Betrayal in Antara） | 公開中 | [BetrayalAntara_JP.zip](https://github.com/higesho/betrayal-ja/releases/tag/antara-v1.0) |
| [リターン・トゥ・クロンドール](https://higesho.github.io/returntokrondor-ja/)（Return to Krondor） | 公開中 | [ReturnToKrondor_JP.zip](https://github.com/higesho/returntokrondor-ja/releases/tag/returntokrondor-v1.0.1) |

入れ方と外し方は、サイトをご覧ください。
パッチは、ゲームのファイルを書き換えません。配布物には原作のプログラムやデータは入っていません。

## ソース

`src/krondor/` と `src/antara/` は、それぞれの日本語化 DLL（`winmm.dll`）のソースです。Visual Studio 2022 の `build.bat` でビルドします。訳文と文字のデータ（`patch.bin`）は入っていないので、ビルドしただけの DLL では日本語になりません。リターン・トゥ・クロンドールのソースは、[returntokrondor-ja](https://github.com/higesho/returntokrondor-ja) にあります。

DLL は、プログラムの中の位置を固定値で持たず、起動時にパターン（`sigs.h`）で探します。

## ご意見・誤訳の報告

誤訳や不自然な訳に気づいたら、Issues で教えてください。

## クレジット・権利

- Betrayal at Krondor・Betrayal in Antara・Return to Krondor の権利は原作の権利者にあります。ゲームの画像・文章の権利は原作の権利者にあります。
- 文字の表示には、東雲フォント（パブリックドメイン）と美咲フォント（Copyright(C) 2002-2021 Num Kadoma）を使っています。
- 画像の文字には、Corporate Yawamin（SIL Open Font License 1.1）を使っています。
