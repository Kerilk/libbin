#ifndef LIBBIN_C_H__
#define LIBBIN_C_H__
#include "./half.h"
#include "./pghalf.h"
#include "./libbin_endian.h"
#include "./libbin_io.h"
#ifdef HAVE_RUBY_RACTOR_H
#include "ruby/ractor.h"
#endif

#ifdef HAVE_RB_GC_MARK_MOVABLE
#define LIBBIN_GC_MARK(v) rb_gc_mark_movable(v)
#else
#define LIBBIN_GC_MARK(v) rb_gc_mark(v)
#endif

#if defined(__GNUC__) || defined(__clang__)
#define LIBBIN_ATOMIC_LOAD(ptr)       __atomic_load_n((ptr), __ATOMIC_ACQUIRE)
#define LIBBIN_ATOMIC_STORE(ptr, val) __atomic_store_n((ptr), (val), __ATOMIC_RELEASE)
#define LIBBIN_ATOMIC_INC(ptr)        __atomic_add_fetch((ptr), 1, __ATOMIC_ACQ_REL)
#else
#define LIBBIN_ATOMIC_LOAD(ptr)       (*(ptr))
#define LIBBIN_ATOMIC_STORE(ptr, val) (*(ptr) = (val))
#define LIBBIN_ATOMIC_INC(ptr)        (++(*(ptr)))
#endif

#define LIBBIN_MAX_FRAMES 64
#define LIBBIN_INLINE_STATES 16

struct libbin_ctx;

typedef struct cStructure_state {
  VALUE __input;
  VALUE __output;
  VALUE __input_big;
  VALUE __output_big;
  VALUE __parent;
  VALUE __index;
  VALUE __position;
  VALUE __cur_position;
  VALUE __offset;
  VALUE __condition;
  VALUE __type;
  VALUE __length;
  VALUE __count;
  VALUE __iterator;
  VALUE __value;
  /* non-VALUE fields below; cStructure_mark / cStructure_compact cover all VALUEs above */
  struct libbin_ctx *active_ctx;
  uint8_t on_heap;
} cStructure_state_t;

typedef struct libbin_frame {
  VALUE self;
  VALUE field;
  VALUE index;
  cStructure_state_t *prev_state;
  uint8_t mode; /* 0 = load, 1 = dump, 2 = convert */
} libbin_frame_t;

typedef struct libbin_ctx {
  libbin_io_t in_io;
  libbin_io_t out_io;
  VALUE pending_index;
  uint8_t has_in;
  uint8_t has_out;
  size_t frame_depth;
  libbin_frame_t frames[LIBBIN_MAX_FRAMES];
  cStructure_state_t inline_states[LIBBIN_INLINE_STATES];
} libbin_ctx_t;

libbin_ctx_t *libbin_ctx_from_parent(VALUE parent, VALUE input, VALUE output, uint8_t mode);
void libbin_ctx_sync_to_ruby(libbin_ctx_t *ctx);
void libbin_ctx_sync_from_ruby(libbin_ctx_t *ctx);
void libbin_apply_in_offset_limit(libbin_io_t *io, VALUE off_val, VALUE lim_val);

#include "./data_types.h"

extern VALUE mLibBin;
extern VALUE cField;
extern VALUE eLibBinError;
extern VALUE eLibBinEOFError;
extern VALUE eLibBinValidationError;
extern VALUE eLibBinAlignmentError;
extern VALUE sym_eof;

#endif
