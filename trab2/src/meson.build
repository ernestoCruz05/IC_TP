# Os programas do Trabalho 2 serão adicionados aqui.

executable(
  'histogram_demo',
  'histogram_demo.c',
  dependencies: m_dep,
  install: false,
)

executable(
  'img_hist',
  [
    'img_hist.c',
    'img_hist_io.c',
    'histogram_stats.c',
    'histogram_svg.c',
  ],
  dependencies: m_dep,
  install: false,
)

executable(
  'img_quant',
  [
    'img_quant.c',
    'img_hist_io.c',
  ],
  install: false,
)

executable(
  'img_cmp',
  [
    'img_cmp.c',
    'img_hist_io.c',
  ],
  dependencies: m_dep,
  install: false,
)

executable(
  'img_lossless_enc',
  [
    'img_lossless_enc.c',
    'img_hist_io.c',
    'bitstream.c',
    'lossless_codec.c',
  ],
  install: false,
)

executable(
  'img_lossless_dec',
  [
    'img_lossless_dec.c',
    'bitstream.c',
    'lossless_codec.c',
  ],
  install: false,
)

executable(
  'img_lossy_enc',
  [
    'img_lossy_enc.c',
    'lossy_codec.c',
    'haar_transform.c',
    'dct_transform.c',
    'img_hist_io.c',
    'bitstream.c',
  ],
  dependencies: m_dep,
  install: false,
)

executable(
  'img_lossy_dec',
  [
    'img_lossy_dec.c',
    'lossy_codec.c',
    'haar_transform.c',
    'dct_transform.c',
    'img_hist_io.c',
    'bitstream.c',
  ],
  dependencies: m_dep,
  install: false,
)

static_library(
  'haar_transform',
  'haar_transform.c',
  install: false,
)

executable(
  'haar_stats_demo',
  ['haar_stats_demo.c', 'haar_transform.c', 'img_hist_io.c', 'bitstream.c'],
  dependencies: m_dep,
  install: false,
)

executable(
  'dct_demo',
  ['dct_demo.c', 'dct_transform.c'],
  dependencies: m_dep,
  install: false,
)
