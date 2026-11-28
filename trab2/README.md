# Trabalho 2 — Imagens

Enunciado: [trab2.pdf](trab2.pdf).

Esta pasta fica dedicada ao segundo trabalho, sobre análise, quantização e
compressão de imagens RAW, PGM e PPM. 

O código, os datasets, os scripts de teste e os relatórios do Trabalho 2 ficam
organizados nesta pasta.

## `img_hist`

A versão atual de `img_hist` lê PGM binário P5, PPM binário P6 e RAW. PGM e PPM
aceitam `Maxval` até 65535; amostras acima de 255 são lidas em dois bytes
big-endian. Para RAW, é preciso indicar dimensões e profundidade; para RAW de 16 bits também se indica a endianess (big-endian ou little-endian). PPM é analisado separadamente nos canais R, G e B.

O programa espera uma imagem por ficheiro e rejeita dados adicionais depois
dos pixels.

O código do programa está dividido: `img_hist.c` trata dos argumentos e coordena a análise; `img_hist_io.c` lê os formatos; `histogram_stats.c` calcula histogramas, diferenças e entropias; e `histogram_svg.c` gera os gráficos. Os ficheiros `.h` correspondentes declaram as funções partilhadas.

O programa apresenta o histograma e a entropia dos pixels, calcula as
entropias das diferenças entre vizinhos horizontais e verticais e cria um
gráfico SVG em `out/`. Para histogramas com mais de 256 valores, o gráfico
agrupa valores em até 256 colunas; as contagens e entropias continuam a usar os
valores exatos.

Também pode analisar apenas um intervalo de bits dos pixels. Por exemplo,
`0-5` seleciona os seis bits menos significativos. O histograma é calculado
com os valores selecionados antes das diferenças.

```sh
meson setup build-trab2 trab2  # só na primeira configuração
meson compile -C build-trab2

./build-trab2/src/img_hist trab2/dataset/imgs-pgm8/lena.pgm
./build-trab2/src/img_hist --bit-range 0-5 \
    trab2/dataset/imgs-pgm8/lena.pgm

# PPM: cria gráficos separados e sobrepostos para R, G e B
./build-trab2/src/img_hist trab2/dataset/imgs-ppm/lena.ppm
./build-trab2/src/img_hist --bit-range 0-5 \
    trab2/dataset/imgs-ppm/lena.ppm

# RAW de 16 bits, big-endian; --rows e --cols são as dimensões da imagem
./build-trab2/src/img_hist --format raw --rows 2046 --cols 2048 \
    --bits 16 --endian big \
    trab2/dataset/imgs-raw16/ERIS.2024-01-01T06:15:12.592_u16be-1x2046x2048.raw

# RAW de 8 bits: não é necessário indicar endianess
./build-trab2/src/img_hist --format raw --rows 480 --cols 640 \
    --bits 8 imagem.raw
```

Para um intervalo de bits RAW, acrescenta `--bit-range`, por exemplo,
`--bit-range 0-5`. Os gráficos incluem `_raw_` no nome, como
`out/ERIS.2024-01-01T06:15:12.592_u16be-1x2046x2048_raw_hist.svg`; os gráficos
PGM são guardados, por exemplo, em `out/lena_hist.svg` e
`out/lena_hist_bits0-5.svg`. Para PPM são criados `out/lena_ppm_hist_channels.svg`
e `out/lena_ppm_hist_overlay.svg`, com `bits0-5` acrescentado ao nome quando
se usa `--bit-range`. PPM P6 com `Maxval` entre 256 e 65535 usa dois bytes
big-endian por componente.

## `img_quant`

Quantização escalar uniforme: reduz cada pixel (ou canal, em PPM) a `BITS`
bits e escreve a imagem no formato da entrada. Cada amostra fica com o valor
central do seu intervalo. Para RAW usam-se as mesmas opções de `img_hist`.

```sh
./build-trab2/src/img_quant -b 3 trab2/dataset/imgs-pgm8/lena.pgm lena_q3.pgm
./build-trab2/src/img_quant -b 4 --format raw --rows 480 --cols 640 \
    --bits 8 imagem.raw imagem_q4.raw
```

## `img_cmp`

Compara duas imagens com o mesmo tipo, dimensões e `Maxval`, calculando o erro
máximo absoluto, o MSE e o PSNR em dB (por canal e global no caso PPM). Para
imagens RAW usam-se as mesmas opções de `img_hist`, podendo usar `--orig-raw` ou
`--test-raw` quando apenas uma das imagens é RAW.

```sh
./build-trab2/src/img_cmp trab2/dataset/imgs-pgm8/lena.pgm lena_q3.pgm
./build-trab2/src/img_cmp --format raw --rows 480 --cols 640 --bits 8 \
    imagem.raw imagem_q4.raw
./build-trab2/src/img_cmp --test-raw --rows 512 --cols 512 --bits 8 \
    trab2/dataset/imgs-pgm8/lena.pgm lena.raw
```

## `img_lossless_enc` e `img_lossless_dec`

Codec de imagem sem perdas baseado em predição não-linear MED (JPEG-LS/LOCO-I),
modelação adaptativa por contexto, modo *run-length* e codificação Golomb-Rice
limitada. Em imagens PPM aplica por omissão a transformada reversível de cor
YCoCg-R (pode ser desativada com `-no-rct`). A reconstrução é 100% *bit-exact*
(incluindo os bytes exatos do cabeçalho PGM/PPM original).

```sh
# PGM / PPM
./build-trab2/src/img_lossless_enc trab2/dataset/imgs-pgm8/lena.pgm lena.il
./build-trab2/src/img_lossless_dec lena.il lena_dec.pgm
cmp trab2/dataset/imgs-pgm8/lena.pgm lena_dec.pgm

# RAW 8 bpp
./build-trab2/src/img_lossless_enc -rows 512 -cols 512 imagem.raw imagem.il
./build-trab2/src/img_lossless_dec imagem.il imagem_dec.raw

# RAW 16 bpp (big-endian ou little-endian)
./build-trab2/src/img_lossless_enc -rows 1124 -cols 1124 -bpp 16 -be \
    trab2/dataset/imgs-raw16/jkt19980403_00032950_img0-u16be-1x1124x1124.raw img16.il
./build-trab2/src/img_lossless_dec img16.il img16_dec.raw

# Benchmark comparativo (Exercício 5) — requer build release (-O3) em build-rel
meson setup build-rel --buildtype=release
meson compile -C build-rel
python3 scripts/bench_lossless.py --runs 3 dataset/imgs-pgm8/*.pgm
python3 scripts/bench_lossless.py --runs 3 --no-rct dataset/imgs-ppm/*.ppm
python3 scripts/bench_lossless.py --runs 3 dataset/imgs-raw16/*.raw
```

## `img_lossy_enc` e `img_lossy_dec`

O codec suporta Haar 2D e DCT-II 8×8, seguidas de quantização uniforme e RLE +
Rice. Por omissão usa Haar, `q=50` e dois níveis. `-q` aceita valores de 1 a
100; valores maiores usam um passo menor e tendem a preservar melhor a
qualidade. `-levels` escolhe de 1 a 3 níveis Haar. Para usar DCT, indica-se
`-transform dct`; nesse caso, `-levels` não se aplica. O passo é escalado pelo
`Maxval` para imagens de 8 e 16 bits.

Aceita PGM P5 e PPM P6 com `Maxval` até 65535, e RAW de 8 ou 16 bits. Para RAW
indicam-se as dimensões e a profundidade; para 16 bits também a endianess.
O decoder guarda as dimensões, o formato, a profundidade, o `Maxval`, `q`, os
níveis Haar e a endianess RAW no ficheiro comprimido. Na saída PGM/PPM escreve
um cabeçalho P5/P6 válido; comentários e outros bytes originais do cabeçalho
PNM não são preservados. O formato comprimido é experimental e pode mudar.

```sh
# Haar (por omissão)
./build-trab2/src/img_lossy_enc -q 50 -levels 2 input.pgm image.ily

# DCT-II em blocos 8x8
./build-trab2/src/img_lossy_enc -transform dct -q 30 input.pgm image.ily
./build-trab2/src/img_lossy_dec image.ily decoded.pgm
./build-trab2/src/img_cmp input.pgm decoded.pgm
```

O decoder preserva os coeficientes quantizados, mas a imagem reconstruída pode
diferir do original. A DCT completa blocos de borda repetindo os pixels
extremos; o decoder corta o preenchimento e mantém as dimensões originais.
Comentários do cabeçalho PGM/PPM não são preservados.

### Comparação Haar e DCT

Foram testados os 7 PGM e 35 PPM do dataset. Ensaios de quantização e níveis
Haar apoiaram a escolha de dois níveis por omissão; a comparação de Rice simples
com RLE + Rice favoreceu a combinação RLE + Rice no agregado.

A tabela compara os ficheiros completos, incluindo cabeçalhos, em build release
com LTO. Os valores de `q` foram escolhidos para obter PSNR agregado próximo.

| Transformação | `q` | Tamanho | Tamanho/original | Taxa | PSNR agregado | Codificação | Descodificação |
|---|---:|---:|---:|---:|---:|---:|---:|
| Haar, 2 níveis | 75 | 32,23 MB | 73,32% | 14,18 bpp | 51,56 dB | 3,57 s | 1,94 s |
| DCT-II, blocos 8×8 | 30 | 30,47 MB | 69,32% | 13,41 bpp | 51,63 dB | 3,78 s | 1,74 s |

Neste ensaio, DCT produziu um ficheiro 5,45% menor com PSNR semelhante. Os
tempos são médias de três execuções nos 42 ficheiros; podem variar noutras
máquinas e imagens.
