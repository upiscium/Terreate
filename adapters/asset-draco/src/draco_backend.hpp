#ifndef TERREATE_ADAPTER_ASSET_DRACO_BACKEND_HPP
#define TERREATE_ADAPTER_ASSET_DRACO_BACKEND_HPP

// The single place that includes Draco. Private to this Adapter: it is not installed and no
// public header includes it. The Adapter uses the mesh decoders (`MeshSequentialDecoder`,
// `MeshEdgebreakerDecoder`), `DecoderBuffer`, `Mesh` and the attribute accessors only: no
// encoder, no I/O, no scene, texture or material code.

#include <draco/compression/config/decoder_options.h>
#include <draco/compression/mesh/mesh_decoder.h>
#include <draco/compression/mesh/mesh_edgebreaker_decoder.h>
#include <draco/compression/mesh/mesh_sequential_decoder.h>
#include <draco/core/decoder_buffer.h>
#include <draco/core/draco_types.h>
#include <draco/mesh/mesh.h>
#include <draco/point_cloud/point_cloud.h>

#endif // TERREATE_ADAPTER_ASSET_DRACO_BACKEND_HPP
