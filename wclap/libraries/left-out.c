// Left out of libsndfile and libvorbis: Opus, which the original's libsndfile doesn't know either, and the encoder of
// Vorbis. The plugin only reads files.
#include "common.h"

#include <vorbis/vorbisenc.h>

int ogg_opus_open (SF_PRIVATE* psf) { (void) psf; return SFE_UNIMPLEMENTED; }

int vorbis_encode_init (vorbis_info* i, long c, long r, long a, long b, long d) { (void) i; (void) c; (void) r; (void) a; (void) b; (void) d; return OV_EIMPL; }
int vorbis_encode_setup_managed (vorbis_info* i, long c, long r, long a, long b, long d) { return vorbis_encode_init (i, c, r, a, b, d); }
int vorbis_encode_setup_vbr (vorbis_info* i, long c, long r, float q) { (void) i; (void) c; (void) r; (void) q; return OV_EIMPL; }
int vorbis_encode_init_vbr (vorbis_info* i, long c, long r, float q) { return vorbis_encode_setup_vbr (i, c, r, q); }
int vorbis_encode_setup_init (vorbis_info* i) { (void) i; return OV_EIMPL; }
int vorbis_encode_ctl (vorbis_info* i, int n, void* a) { (void) i; (void) n; (void) a; return OV_EIMPL; }
