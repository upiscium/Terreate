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
