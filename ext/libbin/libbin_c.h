#ifndef LIBBIN_C_H__
#define LIBBIN_C_H__
#include "./half.h"
#include "./pghalf.h"
#include "./libbin_endian.h"
#include "./libbin_io.h"

#define LIBBIN_MAX_FRAMES 64

typedef struct libbin_frame {
  VALUE self;
  VALUE field;
  uint8_t mode; /* 0 = load, 1 = dump, 2 = convert */
} libbin_frame_t;

typedef struct libbin_ctx {
  libbin_io_t in_io;
  libbin_io_t out_io;
  uint8_t has_in;
  uint8_t has_out;
  size_t frame_depth;
  libbin_frame_t frames[LIBBIN_MAX_FRAMES];
} libbin_ctx_t;

libbin_ctx_t *libbin_ctx_from_parent(VALUE parent, VALUE input, VALUE output, uint8_t mode);
void libbin_ctx_sync_to_ruby(libbin_ctx_t *ctx);
void libbin_ctx_sync_from_ruby(libbin_ctx_t *ctx);

#include "./data_types.h"

extern VALUE mLibBin;
extern VALUE cField;

#endif
