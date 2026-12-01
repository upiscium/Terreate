#ifndef TERREATE_ADAPTER_ASSET_MESHOPT_BACKEND_HPP
#define TERREATE_ADAPTER_ASSET_MESHOPT_BACKEND_HPP

// The single place that includes meshoptimizer. Private to this Adapter: it is not installed and
// no public header includes it. The Adapter uses the decoders (`meshopt_decodeVertexBuffer`,
// `meshopt_decodeIndexBuffer`, `meshopt_decodeIndexSequence`) and the decode filters only: no
// encoder, no simplifier, no optimizer.

#include <meshoptimizer.h>

#endif // TERREATE_ADAPTER_ASSET_MESHOPT_BACKEND_HPP
