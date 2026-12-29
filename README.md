# TIVTC24P6

29.97i のテレシネ素材を 24p に戻す AviSynth+ プラグインです。次のスクリプト関数を 1 つの DLL にまとめ、マルチスレッドで動くようにしました。

```
function TIVTC24P6(clip clip){
sclip = clip.nnedi3(field=1)
Interp = clip.AssumeTFF().eedi3(field=1,sclip=sclip)
Deinted = clip.TDeint(order=1,field=1,edeint=Interp)
clip = clip.TFM(mode=6,order=1,PP=4,slow=2,mChroma=true,clip2=Deinted)
clip = clip.TDecimate(mode=1)
return clip
}
```

出力は、この関数をシングルスレッドで先頭から再生したものと 1 ビットも違いません。`Prefetch` を付けても、途中から再生しても、逆順に読んでも同じです。

## 使い方

[Releases](https://github.com/DeepRegular/TIVTC24P6/releases) の zip を展開し、`x64/TIVTC24P6.dll` を `plugins64+` に入れて、これまでどおり呼びます。

```
TIVTC24P6()
...
Prefetch(8)
```

**スクリプト側にある `function TIVTC24P6` は消してください。** プラグインフォルダーから自動で読み込む場合、関数が残っているとそちらが優先され、プラグインは使われません(`LoadPlugin` で明示的に読み込んだ場合はプラグインが優先されます)。

消せない場合は、DLL 名を付けて `TIVTC24P6_TIVTC24P6()` と呼ぶと必ずプラグインが使われます。DLL が入っていなければエラーになるので、古い関数が使われたまま気づかないこともありません。DLL のファイル名は変えないでください。

### 引数

`TIVTC24P6(clip, int "threads")`

- `threads`(既定 0): プラグインの中だけで使うスレッド数です。普段は不要で、末尾の `Prefetch` だけで並列に動きます。後ろに `MT_SERIALIZED` のフィルターがあって CPU が余るときに指定してください。

### 必要なもの

- 64bit の AviSynth+ 3.6 以降
- 8bit の YV12 / YV16 / YV24(YUY2 と高ビット深度は非対応)
- トップフィールドファーストの素材(元の関数と同じく `order=1` 固定)

この処理のために TIVTC・TDeint・nnedi3・eedi3 の DLL を読み込む必要はありません。ほかのフィルターや QTGMC などで使っているなら、そのまま残してください。同時に読み込んでも衝突しません。

## 速さ

1440x1080、4 コアの仮想マシン(Wine 上)での実測です。

| 素材 | 元の関数 | 1 スレッド | Prefetch(4) |
|---|---|---|---|
| テレシネ(出力 240 コマ) | 1.78 秒 | 1.78 秒 | 0.63 秒 |
| 全コマがコーミング(出力 43 コマ) | 28.9 秒 | — | 2.2 秒 |

コーミングの残るコマは eedi3 が重いので、SSE4.1・AVX・AVX2 で書き直しました。元の SSE2 版と比べ、単体で SSE4.1 が約 5.6 倍、AVX が約 7 倍、AVX2 が約 8 倍です。CPU に合わせて自動で選び、結果は変わりません。

## 仕組み

元の関数を `Prefetch` で動かすと、実行するたびに一部のコマが変わります。コマを要求された順番が結果に影響する箇所が 2 つあるためです。

- TFM は、直前に処理したコマのマッチを参照します。
- TDecimate は、直前に判定したサイクルで落としたコマを参照します。

このプラグインでは「直前に処理したもの」ではなく「1 つ前のコマ(サイクル)」を参照します。まだ計算していなければ、必要なところまでさかのぼって先に計算します。

上流から変えた点は、ソース中に `[TIVTC24P6]` と書いてあります。

## 知っておくとよいこと

- 先頭のコマにコーミングが残っていると、TDecimate は全編でマッチ情報を使わず、画の差だけで間引きます。元の関数の挙動をそのまま引き継いでいます。気になる場合は、先頭を数コマ `Trim` してから渡してください。
- eedi3 の SSE2 版は、画面右端で余白の外を読みます。結果が変わらないよう、書き直した版もその読み方に合わせました。
- TDeint には確保した領域の 1 行先を読む不具合があり、まれに落ちます。このプラグインでは直してあります(出力は変わりません)。
- 試験は Linux の Wine 上で行いました。実機の Windows では未確認です。

## ビルド

Linux で `./build-linux-cross.sh` を実行します。clang・lld・llvm(llvm-ml と llvm-rc)と、cargo-xwin が展開する MSVC SDK が必要です。

## ライセンス

GPL-2.0-or-later です。取り込んだソースは次のとおりです。各作者による版ではないので、不具合はこちらのリポジトリへお知らせください。

- [TIVTC / TDeint](https://github.com/pinterf/TIVTC)(tritical、pinterf)
- [eedi3](https://github.com/pinterf/EEDI3)(tritical、Firesledge、Elegant、pinterf)
- [nnedi3](https://github.com/jpsdr/NNEDI3)(tritical、SEt、JPSDR ほか)。配布元に付いていた `gpl.txt` と `COPYING.LGPL` を `src/nnedi3` に入れてあります。

# English

An AviSynth+ plugin that turns telecined 29.97i video back into 24p. It packs the script function shown at the top of this page (nnedi3 + eedi3 + TDeint + TFM + TDecimate) into one DLL and makes it work with multithreading.

The output is bit-identical to that function played from the start on a single thread, with or without `Prefetch` and in whatever order the frames are requested. The original function gives different frames from run to run under `Prefetch`, because TFM and TDecimate depend on which frame was processed last.

Unpack the zip from [Releases](https://github.com/DeepRegular/TIVTC24P6/releases) and copy `x64/TIVTC24P6.dll` to `plugins64+`.

```
TIVTC24P6()
...
Prefetch(8)
```

- Remove any script function named `TIVTC24P6`: it takes precedence over an autoloaded plugin. If you cannot, call `TIVTC24P6_TIVTC24P6()` instead.
- eedi3 has SSE4.1, AVX and AVX2 code, picked to suit the CPU, with the same output.
- `threads` (default 0) runs the plugin on its own threads. It is only useful when a later `MT_SERIALIZED` filter leaves the CPU idle.
- Needs 64-bit AviSynth+ 3.6 or later and 8-bit YV12, YV16 or YV24 input, top field first.
- Tested under Wine, not yet on a real Windows machine.

Licensed under GPL-2.0-or-later. Built from [TIVTC / TDeint](https://github.com/pinterf/TIVTC), [eedi3](https://github.com/pinterf/EEDI3) and [nnedi3](https://github.com/jpsdr/NNEDI3); changes are marked `[TIVTC24P6]` in the source. This is not a release by the original authors.
