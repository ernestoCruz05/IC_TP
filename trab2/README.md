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

O modo por omissão é **Haar→DCT-II 8×8→quantização→RLE + Rice**, com `q=50` e
dois níveis Haar. `-q` aceita valores de 1 a 100. Valores maiores reduzem o
passo de quantização e tendem a preservar melhor a qualidade, criando
ficheiros maiores. `-levels` escolhe de 1 a 3 níveis Haar. Os modos
experimentais Haar e DCT isolada continuam disponíveis com `-transform haar`
e `-transform dct`; `-transform hybrid` é o modo por
omissão. O passo é escalado pelo `Maxval` para imagens de 8 e 16 bits.

No encoder, cada canal é transformado separadamente. Haar representa médias e
detalhes em várias escalas; depois, a DCT-II é aplicada a blocos 8×8 da matriz
resultante. A quantização é a etapa com perdas. O passo usado é
`Delta(q) = (Maxval / 255) * 0.5 * 8^((100-q)/99)`; cada coeficiente é
dividido por esse passo e arredondado a um inteiro. Os inteiros são guardados
com RLE + Rice: sequências de zeros são representadas pela sua quantidade, e
os valores não nulos e as contagens são codificados com parâmetros Rice
escolhidos pelo encoder.

O decoder recupera exatamente os inteiros quantizados, multiplica-os pelo
passo e aplica as inversas DCT e Haar. A DCT completa blocos
nas margens repetindo os valores da última linha e coluna da sua matriz de
entrada; o decoder remove esse preenchimento antes da inversa Haar e mantém as
dimensões originais. No fim, os valores são arredondados e limitados ao
intervalo da imagem. A imagem reconstruída pode diferir da original.

Aceita PGM P5 e PPM P6 com `Maxval` até 65535, e RAW de 8 ou 16 bits. Para RAW
indicam-se as dimensões e a profundidade; para 16 bits também a endianess.
O cabeçalho comprimido guarda as dimensões, o formato, a profundidade, o
`Maxval`, a transformação, `q`, os níveis Haar e a endianess RAW. Na saída
PGM/PPM escreve um cabeçalho P5/P6 válido; comentários e outros bytes
originais do cabeçalho PNM não são preservados.

```sh
# Modo final por omissão: Haar seguido de DCT-II
./build-trab2/src/img_lossy_enc -q 77 -levels 2 input.pgm image.ily
./build-trab2/src/img_lossy_dec image.ily decoded.pgm
./build-trab2/src/img_cmp input.pgm decoded.pgm

# Modos alternativos usados nas experiências
./build-trab2/src/img_lossy_enc -transform haar -q 75 -levels 2 input.pgm haar.ily
./build-trab2/src/img_lossy_enc -transform dct -q 30 input.pgm image.ily

# Curvas taxa-distorção contra JPEG, JPEG 2000 e JPEG XL (Exercício 7), com build-rel
python3 scripts/bench_lossy.py --runs 3 --variants --csv pgm8.csv --plot rd_pgm8.png dataset/imgs-pgm8/*.pgm
python3 scripts/bench_lossy.py --runs 3 --variants --csv ppm.csv --plot rd_ppm.png dataset/imgs-ppm/*.ppm
```

### Ensaios e escolha do modo por omissão

Foram usados 42 ficheiros: 7 PGM, 12 PPM e 23 imagens Kodak PPM. A varredura de
`q` confirmou o compromisso esperado: aumentar `q` melhora o PSNR e aumenta o
tamanho. Também foram comparados 1, 2 e 3 níveis Haar; dois níveis deram o
melhor compromisso observado no conjunto. A comparação entre Rice simples e
RLE + Rice favoreceu RLE + Rice no tamanho total. A versão final usa um passo
uniforme para os coeficientes, controlado por `q`; também foram experimentados
passos diferentes para LL e para as bandas de detalhe.

Para escolher a transformação, os valores de `q` foram ajustados para obter
PSNR agregado próximo. A tabela mostra os ficheiros completos, incluindo cabeçalhos,
e os resultados de uma compilação release, otimizada para velocidade.
A taxa é o tamanho comprimido em bits dividido pelo número de pixels; o PSNR agregado usa o erro total dos
pixels e canais dos 42 ficheiros. Os tempos são médias de três execuções.

| Transformação | `q` | Tamanho | Tamanho/original | Taxa | PSNR agregado | Codificação | Descodificação |
|---|---:|---:|---:|---:|---:|---:|---:|
| Haar, 2 níveis | 75 | 32,23 MB | 73,32% | 14,18 bpp | 51,56 dB | 3,10 s | 1,69 s |
| DCT-II, blocos 8×8 | 30 | 30,47 MB | 69,32% | 13,41 bpp | 51,63 dB | 3,37 s | 1,53 s |
| Haar→DCT-II, 2 níveis | 77 | 29,07 MB | 66,13% | 12,79 bpp | 51,56 dB | 3,87 s | 1,92 s |

Com PSNR semelhante, Haar→DCT produziu ficheiros 9,80% menores que Haar e
4,59% menores que DCT. Por isso, foi escolhido como modo por omissão para
favorecer a taxa-distorção. Foi mais lento a codificar e descodificar; os
tempos podem variar noutras máquinas e imagens. Estes resultados justificam a
escolha para o dataset usado, mas não garantem no entanto o mesmo resultado para qualquer
imagem.
