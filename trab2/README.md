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

A primeira versão do codec lossy usa Haar 2D, quantização uniforme e
codificação RLE + Rice. Por omissão usa `q=50` e dois níveis Haar. `-q` aceita
valores de 1 a 100; valores maiores usam um passo menor e tendem a preservar
melhor a qualidade. `-levels` permite escolher de 1 a 3 níveis. O passo também
é escalado pelo `Maxval`, para manter um comportamento semelhante em imagens
de 8 e 16 bits.

Aceita PGM P5 e PPM P6 com `Maxval` até 65535, e RAW de 8 ou 16 bits. Para RAW
indicam-se as dimensões e a profundidade; para 16 bits também a endianess.
O decoder guarda as dimensões, o formato, a profundidade, o `Maxval`, `q`, os
níveis Haar e a endianess RAW no ficheiro comprimido. Na saída PGM/PPM escreve
um cabeçalho P5/P6 válido; comentários e outros bytes originais do cabeçalho
PNM não são preservados. O formato comprimido é experimental e pode mudar.

```sh
# PGM / PPM
./build-trab2/src/img_lossy_enc -q 50 -levels 2 \
    trab2/dataset/imgs-pgm8/lena.pgm lena.ily
./build-trab2/src/img_lossy_dec lena.ily lena_dec.pgm
./build-trab2/src/img_cmp trab2/dataset/imgs-pgm8/lena.pgm lena_dec.pgm

./build-trab2/src/img_lossy_enc trab2/dataset/imgs-ppm/lena.ppm lena.ily
./build-trab2/src/img_lossy_dec lena.ily lena_dec.ppm
./build-trab2/src/img_cmp trab2/dataset/imgs-ppm/lena.ppm lena_dec.ppm

# RAW de 16 bits, big-endian
./build-trab2/src/img_lossy_enc -q 50 -levels 2 \
    -rows 1124 -cols 1124 -bpp 16 -be \
    trab2/dataset/imgs-raw16/jkt19980403_00032950_img0-u16be-1x1124x1124.raw \
    image.ily
./build-trab2/src/img_lossy_dec image.ily image_dec.raw
./build-trab2/src/img_cmp --format raw --rows 1124 --cols 1124 \
    --bits 16 --endian big \
    trab2/dataset/imgs-raw16/jkt19980403_00032950_img0-u16be-1x1124x1124.raw \
    image_dec.raw
```

O decoder preserva os valores quantizados, mas a imagem reconstruída pode
diferir do original. O codec atual implementa apenas a sequência Haar ->
quantização -> RLE + Rice (as variantes DCT e Haar + DCT ainda serão comparadas).

### Ensaios da variante Haar

Nos ensaios iniciais, `q` foi convertido no passo
`Δ = (Maxval/255) × 0,5 × 8^((100-q)/99)`. Para `Maxval=255`, os passos usados
foram 4,00, 2,42, 1,43, 0,85 e 0,50 para `q=1, 25, 50, 75, 100`. Foram
analisados os 7 PGM e os 35 PPM do dataset, incluindo os 23 Kodak. As tabelas
seguintes mostram o payload experimental RLE + Rice em bits por pixel e o PSNR
agregado. Estes valores não incluem o cabeçalho global nem os comprimentos de
canal do formato `IL03`.

| `q` | PGM payload (bpp) | PGM PSNR (dB) | PPM payload (bpp) | PPM PSNR (dB) |
|---:|---:|---:|---:|---:|
| 1   | 2,605 | 39,69 | 9,594  | 39,29 |
| 25  | 3,377 | 43,42 | 12,108 | 43,27 |
| 50  | 4,332 | 47,48 | 15,216 | 47,53 |
| 75  | 5,282 | 51,43 | 17,835 | 51,58 |
| 100 | 6,528 | 53,48 | 20,637 | 53,82 |

Com `q=50`, também foram comparados 1, 2 e 3 níveis Haar, usando quantização
uniforme e RLE + Rice:

| Níveis | PGM payload (bpp) | PGM PSNR (dB) | PPM payload (bpp) | PPM PSNR (dB) |
|---:|---:|---:|---:|---:|
| 1 | 5,674 | 49,70 | 19,796 | 49,80 |
| 2 | 4,332 | 47,48 | 15,216 | 47,53 |
| 3 | 3,645 | 46,03 | 12,750 | 46,05 |

Mais níveis reduziram o payload, mas também o PSNR. Dois níveis foram mantidos
como valor por omissão, como compromisso entre tamanho e qualidade.

Para decidir se o RLE ajudava, comparámos Rice simples com RLE + Rice nos
mesmos coeficientes quantizados (`q=50`, dois níveis), nos mesmos 42 ficheiros.
As somas dos payloads foram:

| Formato | Rice simples | RLE + Rice | Redução com RLE + Rice |
|---|---:|---:|---:|
| 7 PGM | 3 124 172 B | 2 863 856 B | 8,33% |
| 35 PPM | 26 306 111 B | 24 514 954 B | 6,81% |

RLE + Rice foi menor nos 7 PGM e em 26 dos 35 PPM; em alguns canais PPM, Rice
simples foi ligeiramente menor. RLE + Rice acabou por ser o escolhido para a
versão atual.

Por fim, medimos ficheiros completos produzidos pelo encoder `IL03`, já com o
cabeçalho e os metadados. São exemplos representativos, com `q=50` e dois
níveis Haar:

| Imagem | Original | Comprimido | PSNR | Erro absoluto máximo |
|---|---:|---:|---:|---:|
| Lena PGM 8-bit | 262 159 B | 168 272 B | 47,09 dB | 4 |
| Lena PPM 8-bit | 786 447 B | 522 003 B | 47,12 dB | 4 |
| JKT RAW 16-bit | 2 526 752 B | 99 771 B | 52,04 dB | 908 |

Também foram testados PGM e PPM de 16 bits, RAW8 e RAW16 em big e
little-endian. Os ficheiros de 16 bits PGM/PPM mantiveram as dimensões e o
`Maxval`; os RAW reconstruídos foram comparados usando a endianess correspondente.
Uma imagem PGM constante de 4×4 foi reconstruída sem erro. Estes resultados
validam os caminhos testados, mas não substituem uma avaliação no dataset
completo com o codec final.

| Caso sintético | Erro absoluto máximo | PSNR |
|---|---:|---:|
| PGM 16-bit, 7×5 | 442 | 49,66 dB |
| PPM 16-bit, 7×5 | 669 | 48,56 dB |
| RAW8, 8×8 | 2 | 48,48 dB |
| RAW16 big/little-endian, 8×8 | 307 | 51,57 dB |
| PGM constante, 4×4 | 0 | infinito |
| PGM, 2×2, `q=100`, um nível | 1 | 54,15 dB |
