#ifndef DATA_TYPES_H__
#define DATA_TYPES_H__

#include "./libbin_io.h"

union float_u {
  float f;
  uint32_t i;
};

typedef enum {
  SCALAR_NONE = 0,
  SCALAR_HALF,    SCALAR_HALF_LE,    SCALAR_HALF_BE,
  SCALAR_PGHALF,  SCALAR_PGHALF_LE,  SCALAR_PGHALF_BE,
  SCALAR_INT8,    SCALAR_INT8_LE,    SCALAR_INT8_BE,
  SCALAR_UINT8,   SCALAR_UINT8_LE,   SCALAR_UINT8_BE,
  SCALAR_INT16,   SCALAR_INT16_LE,   SCALAR_INT16_BE,
  SCALAR_UINT16,  SCALAR_UINT16_LE,  SCALAR_UINT16_BE,
  SCALAR_INT32,   SCALAR_INT32_LE,   SCALAR_INT32_BE,
  SCALAR_UINT32,  SCALAR_UINT32_LE,  SCALAR_UINT32_BE,
  SCALAR_INT64,   SCALAR_INT64_LE,   SCALAR_INT64_BE,
  SCALAR_UINT64,  SCALAR_UINT64_LE,  SCALAR_UINT64_BE,
  SCALAR_FLT,     SCALAR_FLT_LE,     SCALAR_FLT_BE,
  SCALAR_DOUBLE,  SCALAR_DOUBLE_LE,  SCALAR_DOUBLE_BE,
  SCALAR_STR,
  SCALAR_ZSTR,
  SCALAR_SKIP,
  SCALAR_ALIGN_TO,
  SCALAR_COUNT
} libbin_scalar_kind_t;

extern VALUE cScalar;
extern VALUE cDataShape;
extern VALUE cDataRange;
extern VALUE cStructure;
extern ID id_default_big_p;
extern int libbin_scalar_overridden;

void define_cScalar(void);
void libbin_copy_bytes(libbin_io_t *in_io, libbin_io_t *out_io, size_t cnt);
libbin_scalar_kind_t libbin_lookup_scalar_kind(VALUE klass);
size_t libbin_scalar_elem_size(libbin_scalar_kind_t kind);
VALUE libbin_scalar_load_fast(libbin_scalar_kind_t kind, libbin_io_t *io, int input_big, VALUE length);
void libbin_scalar_dump_fast(libbin_scalar_kind_t kind, VALUE value, libbin_io_t *io, int output_big, VALUE length);
VALUE libbin_scalar_convert_fast(libbin_scalar_kind_t kind, libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length);

#endif
