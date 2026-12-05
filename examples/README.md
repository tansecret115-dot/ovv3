# Example projects

`demo.ovv3proj` shows keyframed parameters and the built-in effects.

```sh
ovv3 render examples/demo.ovv3proj -o demo.avi       # uncompressed AVI
ovv3 render examples/demo.ovv3proj -o frames/        # PPM frame sequence
```

## .ovv3proj format

```
size <w> <h>
fps <n>
duration <seconds>

layer type=color   r=<0-255> g=<0-255> b=<0-255> start=<s> end=<s>
layer type=pattern pattern=checker|gradient|bars start=<s> end=<s>
layer type=ppm     file=<path.ppm> start=<s> end=<s>
  effect <name> [<param>=<v>|<param>=v1@t1,v2@t2,...] [hold|smooth]
```

Effect parameters may be constant (`angle=90`) or keyframed
(`angle=0@0,360@1,0@2`). The optional trailing `hold` or `smooth` applies to every
keyframed parameter of that effect line (default is `linear`).

Effects and parameters:

| effect | parameters |
|---|---|
| invert | – |
| grayscale | – |
| mirror | axis (0 = horizontal, 1 = vertical) |
| swirl | angle (degrees) |
| wave | amp (pixels), wavelength (pixels) |
| blur | radius (pixels) |
