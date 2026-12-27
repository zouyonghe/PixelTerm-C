# Release 编译选项对比

保留默认 `-O2`。本机 `-O2 -flto` 将可执行文件缩小了 7.1%，但 RGBA 处理耗时中位数增加 4.8%，小于一倍基线 MAD。没有一组选项在各项负载下都稳定提速。

基线 `4cda245`，基准程序 [#101](https://github.com/zouyonghe/PixelTerm-C/pull/101) 的 `5421808`，Apple M1 Pro，macOS，Apple Clang 21。四种配置使用独立构建目录和 `EXTRA_CFLAGS=-Werror`。每项预热一轮，随后轮换起始配置运行 12 轮。前五项为耗时中位数 ± 中位绝对偏差（毫秒），最后一项为可执行文件大小（字节），耗时和体积均越小越好。测试期间机器有其他负载，微小差异不宜外推。

| 用例 | -O2 | -O3 | -O2 -flto | -O3 -flto |
|---|---:|---:|---:|---:|
| image rgba | 583.7 ± 36.7 | 590.8 ± 54.1 | 611.8 ± 39.4 | 599.9 ± 61.0 |
| image render-vivid | 163.6 ± 4.8 | 161.0 ± 1.9 | 159.9 ± 1.6 | 159.7 ± 2.6 |
| video play-off | 278.1 ± 16.0 | 287.0 ± 26.3 | 282.1 ± 16.1 | 275.6 ± 12.2 |
| video play-vivid | 354.7 ± 3.3 | 352.6 ± 1.8 | 353.2 ± 2.4 | 353.6 ± 1.2 |
| image scan | 66.9 ± 2.1 | 70.4 ± 3.4 | 67.1 ± 2.4 | 71.4 ± 4.1 |
| pixelterm（字节） | 314264 | 312216 | 292024 | 308648 |

在基线源码目录中，将 `bench` 指向上述基准程序的 `benchmarks` 目录，`fixtures` 指向空的临时目录。以下以 `-O2 -flto` 为例，切换配置时同时更换 `OBJDIR` 和 `BINDIR`，所有配置共用一份样本：

```sh
python3 "$bench/generate.py" "$fixtures"
make -f "$bench/Makefile" OBJDIR=objl BINDIR=binl OPTIMIZATION_CFLAGS='-O2 -flto' \
    EXTRA_CFLAGS=-Werror benchmarks binl/pixelterm
wc -c binl/pixelterm
binl/benchmarks/image rgba
binl/benchmarks/image render-vivid "$fixtures/image-fixtures"
binl/benchmarks/video play-off "$fixtures/clip-4k24.mp4"
binl/benchmarks/video play-vivid "$fixtures/clip-4k24.mp4"
binl/benchmarks/image scan "$fixtures/image-fixtures/mixed"
```
