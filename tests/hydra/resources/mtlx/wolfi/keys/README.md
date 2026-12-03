# Shader key fixtures

Variants of materials in `../../examples` and `..` for
`MaterialGeneratorTest`'s key checks:

- `brass_equivalent.mtlx`: `standard_surface_brass_tiled.mtlx` with other
  names, other values, its node graph's nodes at the top level, inputs in
  another order and a default authored explicitly. Same key, other parameters.
- `brass_reshaped.mtlx`: the brass graph with one more connection (the
  roughness texture also drives `specular`). Different key.
- `unlit_resampled.mtlx`: `../surface_unlit_textured.mtlx` with other address
  modes, filter, file and values. Same key, other sampler and parameters.
