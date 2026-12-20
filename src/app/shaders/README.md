# Shaders

The `.qsb` files are the `.vert` and `.frag` sources, translated for every graphics API Qt
draws with. They are committed, so a build needs no shader tools. After changing a source, bake
it again with Qt's `qsb` and commit both:

```
qsb --glsl "300 es,150,120" --hlsl 50 --msl 12 -o picture.vert.qsb picture.vert
qsb --glsl "300 es,150,120" --hlsl 50 --msl 12 -o picture.frag.qsb picture.frag
```

`qsb` comes with Qt's Shader Tools module. That module is not linked into kvmux; only the
files it writes are used.
