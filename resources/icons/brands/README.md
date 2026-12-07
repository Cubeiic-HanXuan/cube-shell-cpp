# Product and provider marks

These files identify the integrated products. Brand colors are not UI theme colors.
The application embeds and directly renders these SVGs with QtSvg's QSvgRenderer.
It needs no network access or SVG image-format plugin for brand icons. Parsed
renderers are shared across controls; QPixmapCache holds bounded, disposable
rasters for the requested pixel dimensions, theme and disabled state. A larger
icon or higher screen DPR is rendered from the vector source at that resolution.
There are no generated PNG copies or PNG fallbacks in this brand resource set.

Sources retrieved on 2026-12-05:

- Claude, Claude Code, DeepSeek, OpenAI, Gemini, OpenRouter, Kimi, MiniMax, Zhipu,
  Qwen, Doubao, Spark and Baichuan: https://github.com/lobehub/lobe-icons/tree/master/packages/static-svg/icons
  (`claude-color.svg`, `claudecode-color.svg`, `deepseek-color.svg`, `openai.svg`,
  `gemini-color.svg`, `openrouter.svg`, `kimi-color.svg`, `minimax-color.svg`,
  `zhipu-color.svg`, `qwen-color.svg`, `doubao-color.svg`, `spark-color.svg`,
  `baichuan-color.svg`). MIT notice: `LICENSE-LobeHub.txt`.
- Hermes: https://github.com/NousResearch/hermes-agent/tree/main/assets
  (`nous-girl-black.svg` / `nous-girl-white.svg`). MIT notice: `LICENSE-Hermes.txt`.
- Xiaomi: https://github.com/simple-icons/simple-icons/blob/develop/icons/xiaomi.svg
  rendered with its orange `#FF6900`. CC0 notice: `LICENSE-SimpleIcons.txt`.
- Kubernetes: https://github.com/cncf/artwork/blob/main/projects/kubernetes/icon/color/kubernetes-icon-color.svg
  (blue badge with an opaque white wheel). Upstream notice: `LICENSE-CNCF.md`.
- Docker and Nginx (retrieved 2026-12-06):
  https://github.com/simple-icons/simple-icons/blob/15.0.0/icons/docker.svg
  and https://github.com/simple-icons/simple-icons/blob/develop/icons/nginx.svg.
  Docker retains the familiar container whale, filled `#1D63ED`. Nginx uses
  `#009639` with a white backing for the N. CC0 notice: `LICENSE-SimpleIcons.txt`.
- CubeShell: vector reconstruction of the project's existing `logo.png`,
  preserving its red hexagons, white inset and rounded corners.

For SVGs using `currentColor`, the renderer resolves that color to `#18181B` for
light surfaces and `#FAFAFA` for dark surfaces. Fixed brand fills remain intact.
Hermes uses the two upstream variants. Other marks use the same SVG in both themes.
Hover and selection do not recolor the images; disabled icons use 40% opacity.
The bundled licenses cover the artwork files; product names and marks belong to
their respective owners.
