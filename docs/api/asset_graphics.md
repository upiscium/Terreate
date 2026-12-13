# Asset-Graphics Integration

```{doxygennamespace} terreate::integration::asset_graphics
:members:
:no-link:
```

The CPU-only glyph quad data (`GlyphIndex`, `GlyphInstance`, `buildGlyphInstances`, `screenPxRange`; #344
part 1) is described in [Glyph quads](../architecture/asset_graphics_glyph.md).

The glyph atlas on the GPU (`planGlyphAtlasUpload`, `createGlyphAtlasImage`, `glyphAtlasUploadItems`,
`glyphAtlasViewDescription`, `glyphAtlasSamplerDescription`, `checkGlyphAtlasSupport`, and the
`GlyphAtlasGpu` convenience; #344 part 2) is described in
[The GPU atlas](../architecture/asset_graphics_glyph.md).

The baseline glyph shaders (offline SPIR-V: `glyphShaderSpirv`, per placement of the per-draw data, `GlyphDataPlacement` (`uniform`, the standard, or `push`; REQUIRED, no default), `GlyphDrawUniforms`, `GlyphPushConstants`), the pipeline, descriptor and
vertex-layout descriptions (`glyphPipelineDescription`, `glyphDescriptorSetLayoutDescription`, `glyphVertexLayout`), the
descriptor write (`updateGlyphAtlasDescriptor`) and the draw recorder (`recordGlyphDraw`; #344 part 3) are described in
[Shaders, descriptions and the draw helper](../architecture/asset_graphics_glyph.md).

The whole path from a baked atlas to pixels, with the example `examples/text` as the reference (#344 part 4), is
"Drawing text with a baked atlas" in [Glyph quads](../architecture/asset_graphics_glyph.md).

The GPU half of image-based lighting (`planIblUpload`, `createIblImages`, `iblUploadItems`, `iblSpecularViewDescription`,
`iblSpecularSamplerDescription`, `checkIblSupport`, `checkIblLimits`, `packSh9ForGpu` and the `IblGpu` convenience; #290
part 4) is described in [Image-based lighting on the GPU](../architecture/asset_graphics_ibl.md).
