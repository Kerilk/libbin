#include <string.h>
#include "ruby.h"
#include "./libbin_c.h"

VALUE cDataShape;
VALUE cDataRange;
VALUE cScalar;

ID id_read, id_write, id_tell, id_seek, id_readline, id_eof_p;
ID id_string, id_pos, id_pos_eq, id_closed_read_p, id_closed_write_p, id_StringIO;
ID id_default_endian;
ID id_kw_endian, id_kw_input_endian, id_kw_output_endian;
ID id_kw_length, id_kw_offset, id_kw_limit, id_kw_parent, id_kw_index;
ID id_kw_previous_offset, id_kw_kind;
static ID id_bytesize;
static ID id_fill;
static ID id_Padding;
VALUE rb_str_nul;
VALUE sym_eof = Qnil;
VALUE sym_little = Qnil;
VALUE sym_big = Qnil;
VALUE cStringIO_cached = Qnil;

int libbin_scalar_overridden = 0;
static int libbin_defining_scalars = 0;

static VALUE cScalar_classes[SCALAR_COUNT];

typedef VALUE (*scalar_load_fn_t)(libbin_io_t *io, int input_big, VALUE length);
typedef void  (*scalar_dump_fn_t)(VALUE value, libbin_io_t *io, int output_big, VALUE length);
typedef VALUE (*scalar_convert_fn_t)(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length);

static scalar_load_fn_t    scalar_load_fns[SCALAR_COUNT];
static scalar_dump_fn_t    scalar_dump_fns[SCALAR_COUNT];
static scalar_convert_fn_t scalar_convert_fns[SCALAR_COUNT];

int libbin_default_big(void) {
  VALUE sym = rb_funcall(mLibBin, id_default_endian, 0);
  if (sym == sym_big)
    return 1;
  if (sym == sym_little)
    return 0;
  rb_raise(rb_eArgError, "default_endian must be :little or :big (got %+" PRIsVALUE ")", sym);
}

int libbin_resolve_endian_arg(VALUE endian) {
  if (endian == sym_little)
    return 0;
  if (endian == sym_big)
    return 1;
  if (NIL_P(endian) || endian == Qundef)
    return libbin_default_big();
  rb_raise(rb_eArgError, "endian must be :little, :big, or nil (got %+" PRIsVALUE ")", endian);
}

void libbin_validate_endian_arg(VALUE endian) {
  if (NIL_P(endian) || endian == Qundef || endian == sym_little || endian == sym_big)
    return;
  rb_raise(rb_eArgError, "endian must be :little, :big, or nil (got %+" PRIsVALUE ")", endian);
}

void libbin_extract_load_kwargs(int argc, VALUE *argv, VALUE *input, VALUE *endian,
                                VALUE *length, VALUE *offset, VALUE *limit, VALUE *parent, VALUE *index) {
  VALUE opts = Qnil;
  rb_scan_args(argc, argv, "1:", input, &opts);
  VALUE end = Qnil, len = Qnil, off = Qnil, lim = Qnil, par = Qnil, idx = Qnil;
  if (!NIL_P(opts)) {
    static ID kw_ids[6];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_length;
      kw_ids[2] = id_kw_offset;
      kw_ids[3] = id_kw_limit;
      kw_ids[4] = id_kw_parent;
      kw_ids[5] = id_kw_index;
    }
    VALUE kw_vals[6] = { Qundef, Qundef, Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 6, kw_vals);
    if (kw_vals[0] != Qundef) end = kw_vals[0];
    if (kw_vals[1] != Qundef) len = kw_vals[1];
    if (kw_vals[2] != Qundef) off = kw_vals[2];
    if (kw_vals[3] != Qundef) lim = kw_vals[3];
    if (kw_vals[4] != Qundef) par = kw_vals[4];
    if (kw_vals[5] != Qundef) idx = kw_vals[5];
  }
  if (endian) *endian = end;
  if (length) *length = len;
  if (offset) *offset = off;
  if (limit)  *limit = lim;
  if (parent) *parent = par;
  if (index)  *index = idx;
}

void libbin_extract_dump_kwargs(int argc, VALUE *argv, VALUE *value, VALUE *output,
                                VALUE *endian, VALUE *length, VALUE *parent, VALUE *index) {
  VALUE opts = Qnil;
  rb_scan_args(argc, argv, "2:", value, output, &opts);
  VALUE end = Qnil, len = Qnil, par = Qnil, idx = Qnil;
  if (!NIL_P(opts)) {
    static ID kw_ids[4];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_length;
      kw_ids[2] = id_kw_parent;
      kw_ids[3] = id_kw_index;
    }
    VALUE kw_vals[4] = { Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 4, kw_vals);
    if (kw_vals[0] != Qundef) end = kw_vals[0];
    if (kw_vals[1] != Qundef) len = kw_vals[1];
    if (kw_vals[2] != Qundef) par = kw_vals[2];
    if (kw_vals[3] != Qundef) idx = kw_vals[3];
  }
  if (endian) *endian = end;
  if (length) *length = len;
  if (parent) *parent = par;
  if (index)  *index = idx;
}

void libbin_extract_convert_kwargs(int argc, VALUE *argv, VALUE *input, VALUE *output,
                                   VALUE *input_endian, VALUE *output_endian, VALUE *length, VALUE *parent, VALUE *index) {
  VALUE opts = Qnil;
  rb_scan_args(argc, argv, "2:", input, output, &opts);
  VALUE in_end = Qnil, out_end = Qnil, len = Qnil, par = Qnil, idx = Qnil;
  if (!NIL_P(opts)) {
    static ID kw_ids[5];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_input_endian;
      kw_ids[1] = id_kw_output_endian;
      kw_ids[2] = id_kw_length;
      kw_ids[3] = id_kw_parent;
      kw_ids[4] = id_kw_index;
    }
    VALUE kw_vals[5] = { Qundef, Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 5, kw_vals);
    if (kw_vals[0] != Qundef) in_end = kw_vals[0];
    if (kw_vals[1] != Qundef) out_end = kw_vals[1];
    if (kw_vals[2] != Qundef) len = kw_vals[2];
    if (kw_vals[3] != Qundef) par = kw_vals[3];
    if (kw_vals[4] != Qundef) idx = kw_vals[4];
  }
  if (input_endian)  *input_endian = in_end;
  if (output_endian) *output_endian = out_end;
  if (length) *length = len;
  if (parent) *parent = par;
  if (index)  *index = idx;
}

void libbin_extract_size_kwargs(int argc, VALUE *argv, VALUE *value, VALUE *previous_offset,
                                VALUE *length, VALUE *parent, VALUE *index) {
  VALUE opts = Qnil;
  *value = Qnil;
  rb_scan_args(argc, argv, "01:", value, &opts);
  VALUE prev = INT2FIX(0), len = Qnil, par = Qnil, idx = Qnil;
  if (!NIL_P(opts)) {
    static ID kw_ids[4];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_previous_offset;
      kw_ids[1] = id_kw_length;
      kw_ids[2] = id_kw_parent;
      kw_ids[3] = id_kw_index;
    }
    VALUE kw_vals[4] = { Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 4, kw_vals);
    if (kw_vals[0] != Qundef && !NIL_P(kw_vals[0])) prev = kw_vals[0];
    if (kw_vals[1] != Qundef) len = kw_vals[1];
    if (kw_vals[2] != Qundef) par = kw_vals[2];
    if (kw_vals[3] != Qundef) idx = kw_vals[3];
  }
  if (previous_offset) *previous_offset = prev;
  if (length) *length = len;
  if (parent) *parent = par;
  if (index)  *index = idx;
}

void libbin_extract_shape_kwargs(int argc, VALUE *argv, VALUE *value, VALUE *previous_offset,
                                 VALUE *kind, VALUE *length, VALUE *parent, VALUE *index) {
  VALUE opts = Qnil;
  *value = Qnil;
  rb_scan_args(argc, argv, "01:", value, &opts);
  VALUE prev = INT2FIX(0), knd = cDataShape, len = Qnil, par = Qnil, idx = Qnil;
  if (!NIL_P(opts)) {
    static ID kw_ids[5];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_previous_offset;
      kw_ids[1] = id_kw_kind;
      kw_ids[2] = id_kw_length;
      kw_ids[3] = id_kw_parent;
      kw_ids[4] = id_kw_index;
    }
    VALUE kw_vals[5] = { Qundef, Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 5, kw_vals);
    if (kw_vals[0] != Qundef && !NIL_P(kw_vals[0])) prev = kw_vals[0];
    if (kw_vals[1] != Qundef && !NIL_P(kw_vals[1])) knd = kw_vals[1];
    if (kw_vals[2] != Qundef) len = kw_vals[2];
    if (kw_vals[3] != Qundef) par = kw_vals[3];
    if (kw_vals[4] != Qundef) idx = kw_vals[4];
  }
  if (previous_offset) *previous_offset = prev;
  if (kind)   *kind = knd;
  if (length) *length = len;
  if (parent) *parent = par;
  if (index)  *index = idx;
}

static VALUE cScalar_always_align(VALUE self) {
  (void)self;
  return Qfalse;
}

static VALUE cScalar_singleton_method_added(VALUE self, VALUE mid) {
  (void)mid;
  if (!libbin_defining_scalars &&
      (self == cScalar || libbin_lookup_scalar_kind(self) != SCALAR_NONE))
    LIBBIN_ATOMIC_STORE(&libbin_scalar_overridden, 1);
  return Qnil;
}

/* Initialize a lightweight libbin_io_t for standalone Scalar.{load,dump,convert} calls:
 * fast-path String and IO::Buffer directly (zero extra Ruby calls), keep StringIO/IO
 * on generic read/write (1 Ruby call instead of closed?/string/pos/pos=). */
static inline void libbin_io_init_standalone(libbin_io_t *bio, VALUE io, int writable) {
  if (RB_TYPE_P(io, T_STRING)) {
    libbin_io_init(bio, io, writable);
    return;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (rb_obj_class(io) == rb_cIOBuffer) {
    libbin_io_init(bio, io, writable);
    return;
  }
#endif
  libbin_io_init_generic_raw(bio, io, writable);
}

struct scalar_load_dispatch_args {
  scalar_load_fn_t fn;
  libbin_io_t *bio;
  libbin_ctx_t *pctx;
  int ibig;
  VALUE length;
  ptrdiff_t prev_limit;
};

static VALUE scalar_load_pctx_body(VALUE p) {
  struct scalar_load_dispatch_args *a = (struct scalar_load_dispatch_args *)p;
  return a->fn(&a->pctx->in_io, a->ibig, a->length);
}

static VALUE scalar_load_pctx_ensure(VALUE p) {
  struct scalar_load_dispatch_args *a = (struct scalar_load_dispatch_args *)p;
  a->pctx->in_io.end_limit = a->prev_limit;
  return Qnil;
}

static VALUE scalar_load_standalone_body(VALUE p) {
  struct scalar_load_dispatch_args *a = (struct scalar_load_dispatch_args *)p;
  return a->fn(a->bio, a->ibig, a->length);
}

static VALUE scalar_load_standalone_ensure(VALUE p) {
  struct scalar_load_dispatch_args *a = (struct scalar_load_dispatch_args *)p;
  libbin_io_sync_to_ruby(a->bio);
  return Qnil;
}

static VALUE libbin_scalar_load_dispatch(int argc, VALUE *argv, int need_endian, int force_full_io, scalar_load_fn_t fn) {
  VALUE input, endian, length, offset, limit, parent, index;
  libbin_extract_load_kwargs(argc, argv, &input, &endian, &length, &offset, &limit, &parent, &index);
  (void)index;
  int ibig = 0;
  if (need_endian)
    ibig = libbin_resolve_endian_arg(endian);
  else
    libbin_validate_endian_arg(endian);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, Qnil, 0);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    VALUE res;
    if (!NIL_P(offset) || !NIL_P(limit)) {
      struct scalar_load_dispatch_args a = { fn, NULL, pctx, ibig, length, pctx->in_io.end_limit };
      libbin_apply_in_offset_limit(&pctx->in_io, offset, limit);
      res = rb_ensure(scalar_load_pctx_body, (VALUE)&a, scalar_load_pctx_ensure, (VALUE)&a);
    } else {
      res = fn(&pctx->in_io, ibig, length);
    }
    libbin_ctx_sync_to_ruby(pctx);
    return res;
  }
  libbin_io_t bio;
  if (force_full_io || !NIL_P(offset) || !NIL_P(limit) || length == sym_eof) {
    libbin_io_init(&bio, input, 0);
    if (!NIL_P(offset) || !NIL_P(limit))
      libbin_apply_in_offset_limit(&bio, offset, limit);
    if (bio.kind == LIBBIN_IO_STRINGIO) {
      struct scalar_load_dispatch_args a = { fn, &bio, NULL, ibig, length, -1 };
      return rb_ensure(scalar_load_standalone_body, (VALUE)&a, scalar_load_standalone_ensure, (VALUE)&a);
    }
    return fn(&bio, ibig, length);
  }
  libbin_io_init_standalone(&bio, input, 0);
  return fn(&bio, ibig, length);
}

static VALUE libbin_scalar_dump_dispatch(int argc, VALUE *argv, int need_endian, int force_full_io, scalar_dump_fn_t fn) {
  VALUE value, output, endian, length, parent, index;
  libbin_extract_dump_kwargs(argc, argv, &value, &output, &endian, &length, &parent, &index);
  (void)index;
  int obig = 0;
  if (need_endian)
    obig = libbin_resolve_endian_arg(endian);
  else
    libbin_validate_endian_arg(endian);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    fn(value, &pctx->out_io, obig, length);
    libbin_ctx_sync_to_ruby(pctx);
    return Qnil;
  }
  libbin_io_t bio;
  if (force_full_io) {
    libbin_io_init(&bio, output, 1);
    fn(value, &bio, obig, length);
    libbin_io_sync_to_ruby(&bio);
  } else {
    libbin_io_init_standalone(&bio, output, 1);
    fn(value, &bio, obig, length);
  }
  return Qnil;
}

static VALUE libbin_scalar_convert_dispatch(int argc, VALUE *argv, int need_endian, int same_io_full, scalar_convert_fn_t fn) {
  VALUE input, output, input_endian, output_endian, length, parent, index;
  libbin_extract_convert_kwargs(argc, argv, &input, &output, &input_endian, &output_endian, &length, &parent, &index);
  (void)index;
  int ibig = 0, obig = 0;
  if (need_endian) {
    ibig = libbin_resolve_endian_arg(input_endian);
    obig = NIL_P(output_endian) ? !ibig : libbin_resolve_endian_arg(output_endian);
  } else {
    libbin_validate_endian_arg(input_endian);
    libbin_validate_endian_arg(output_endian);
  }
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, output, 2);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    VALUE res = fn(&pctx->in_io, &pctx->out_io, ibig, obig, length);
    libbin_ctx_sync_to_ruby(pctx);
    return res;
  }
  libbin_io_t in_io, out_io;
  if (same_io_full && input == output) {
    libbin_io_init_generic(&in_io, input, 0);
    libbin_io_init_generic(&out_io, output, 1);
    return fn(&in_io, &out_io, ibig, obig, length);
  }
  if (length == sym_eof) {
    libbin_io_init(&in_io, input, 0);
    libbin_io_init_standalone(&out_io, output, 1);
    VALUE res = fn(&in_io, &out_io, ibig, obig, length);
    libbin_io_sync_to_ruby(&in_io);
    return res;
  }
  libbin_io_init_standalone(&in_io, input, 0);
  libbin_io_init_standalone(&out_io, output, 1);
  return fn(&in_io, &out_io, ibig, obig, length);
}

static inline const char *libbin_read_scalar_data(libbin_io_t *bio, size_t elem_size, VALUE length, long *n_out, VALUE *guard_out) {
  if (length == sym_eof) {
    size_t rem = 0;
    if (libbin_io_remaining_bytes(bio, &rem)) {
      size_t tail = rem % elem_size;
      if (tail != 0)
        rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", tail, elem_size);
      long n = (long)(rem / elem_size);
      *n_out = n;
      if (n == 0) {
        *guard_out = Qnil;
        return "";
      }
      return libbin_io_read_bytes(bio, (size_t)n * elem_size, guard_out);
    } else {
      VALUE raw = libbin_io_read_to_eof(bio);
      size_t raw_len = (size_t)RSTRING_LEN(raw);
      size_t tail = raw_len % elem_size;
      if (tail != 0)
        rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", tail, elem_size);
      *n_out = (long)(raw_len / elem_size);
      *guard_out = raw;
      return RSTRING_PTR(raw);
    }
  }
  long n = RTEST(length) ? NUM2LONG(length) : 1;
  if (n < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);
  *n_out = n;
  if (n == 0) {
    *guard_out = Qnil;
    return "";
  }
  return libbin_io_read_bytes(bio, elem_size * (size_t)n, guard_out);
}

/* align() */
#define MAKE_TYPE_ALIGN(CLASS, MAPPED_TYPE) \
static VALUE CLASS ## _align(VALUE self) {  \
  (void)self;                               \
  return INT2FIX(sizeof(MAPPED_TYPE));      \
}

/* size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil) */
#define MAKE_TYPE_SIZE(CLASS, MAPPED_TYPE)                               \
static VALUE CLASS ## _size(int argc, VALUE* argv, VALUE self) {         \
  (void)self;                                                            \
  VALUE value, previous_offset, length, parent, index;                   \
  libbin_extract_size_kwargs(argc, argv, &value, &previous_offset, &length, &parent, &index); \
  (void)previous_offset; (void)parent; (void)index;                      \
  if (length == sym_eof) {                                               \
    Check_Type(value, T_ARRAY);                                          \
    return ULL2NUM(sizeof(MAPPED_TYPE) * (size_t)RARRAY_LEN(value));     \
  }                                                                      \
  if (RTEST(length)) {                                                   \
    long n = NUM2LONG(length);                                           \
    if (n < 0)                                                           \
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n);     \
    return ULL2NUM(sizeof(MAPPED_TYPE) * (size_t)n);                     \
  } else                                                                 \
    return INT2FIX(sizeof(MAPPED_TYPE));                                 \
}

/* shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil) */
#define MAKE_TYPE_SHAPE(CLASS, MAPPED_TYPE)                                                    \
static VALUE CLASS ## _shape(int argc, VALUE* argv, VALUE self) {                              \
  (void)self;                                                                                  \
  VALUE value, previous_offset, kind, length, parent, index;                                   \
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index); \
  (void)parent; (void)index;                                                                   \
  long long len;                                                                               \
  if (length == sym_eof) {                                                                     \
    Check_Type(value, T_ARRAY);                                                                \
    len = (long long)RARRAY_LEN(value);                                                        \
  } else if (NIL_P(length)) {                                                                  \
    len = 1;                                                                                   \
  } else {                                                                                     \
    len = NUM2LL(length);                                                                      \
    if (len < 0)                                                                               \
      rb_raise(rb_eArgError, "length must be non-negative: %lld", len);                        \
  }                                                                                            \
  VALUE args[] = { previous_offset,                                                            \
    LL2NUM(NUM2LL(previous_offset) - 1 + len * (ptrdiff_t)sizeof(MAPPED_TYPE)) };              \
  return rb_class_new_instance(2, args, kind);                                                 \
}

static inline int libbin_all_plain_numbers(const VALUE *ptr, long n) {
  for (long i = 0; i < n; i++) {
    VALUE v = ptr[i];
    if (!FIXNUM_P(v) && !RB_FLOAT_TYPE_P(v) && !RB_INTEGER_TYPE_P(v))
      return 0;
  }
  return 1;
}

#define MAKE_LOAD_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)              \
do {                                                                           \
  if (RTEST(length)) {                                                         \
    res = rb_ary_new_capa(n);                                                  \
    for (long i = 0; i < n; i++) {                                             \
      MAPPED_TYPE elem;                                                        \
      memcpy(&elem, data + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE)); \
      rb_ary_push(res, RUBY_CONVERT(NATIVE_CONVERT(elem)));                    \
    }                                                                          \
  } else {                                                                     \
    MAPPED_TYPE elem;                                                          \
    memcpy(&elem, data, sizeof(MAPPED_TYPE));                                  \
    res = RUBY_CONVERT(NATIVE_CONVERT(elem));                                  \
  }                                                                            \
} while (0)

#define MAKE_LOAD_ENDIAN(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)        \
do {                                                                       \
  if (!input_big)                                                          \
    MAKE_LOAD_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT ## _ ## le ); \
  else                                                                     \
    MAKE_LOAD_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT ## _ ## be ); \
} while (0)

#define MAKE_LOAD(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                         \
  (void)input_big;                                           \
  MAKE_LOAD_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT); \
} while (0)

/* load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil) */
#define MAKE_TYPE_LOAD(CLASS, MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT, LOAD, NEED_ENDIAN) \
static VALUE CLASS ## _load_fast(libbin_io_t *bio, int input_big, VALUE length) { \
  long n = 0;                                                                  \
  VALUE guard = Qnil;                                                          \
  const char *data = libbin_read_scalar_data(bio, sizeof(MAPPED_TYPE), length, &n, &guard); \
  VALUE res;                                                                   \
  LOAD(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                             \
  RB_GC_GUARD(guard);                                                          \
  return res;                                                                  \
}                                                                              \
static VALUE CLASS ## _load(int argc, VALUE* argv, VALUE self) {               \
  (void)self;                                                                  \
  return libbin_scalar_load_dispatch(argc, argv, NEED_ENDIAN, 0, CLASS ## _load_fast); \
}

#define MAKE_DUMP_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)              \
do {                                                                           \
  if (RTEST(length)) {                                                         \
    Check_Type(value, T_ARRAY);                                                \
    if (RARRAY_LEN(value) < n)                                                 \
      rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", \
          RARRAY_LEN(value), n);                                               \
    if (cnt <= 256) {                                                          \
      char sbuf[256];                                                          \
      if (libbin_all_plain_numbers(RARRAY_CONST_PTR(value), n)) {              \
        const VALUE *elems = RARRAY_CONST_PTR(value);                          \
        for (long i = 0; i < n; i++) {                                         \
          MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(elems[i]));              \
          memcpy(sbuf + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
        }                                                                      \
      } else {                                                                 \
        for (long i = 0; i < n; i++) {                                         \
          MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(rb_ary_entry(value, i))); \
          memcpy(sbuf + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
        }                                                                      \
      }                                                                        \
      libbin_io_write_bytes(bio, sbuf, cnt);                                   \
    } else if (bio->kind != LIBBIN_IO_GENERIC &&                               \
               libbin_all_plain_numbers(RARRAY_CONST_PTR(value), n)) {         \
      char *dst = libbin_io_write_reserve_direct(bio, cnt);                    \
      const VALUE *elems = RARRAY_CONST_PTR(value);                            \
      for (long i = 0; i < n; i++) {                                           \
        MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(elems[i]));                \
        memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
      }                                                                        \
      RB_GC_GUARD(value);                                                      \
    } else {                                                                   \
      VALUE tmp = rb_str_buf_new((long)cnt);                                   \
      char *dst = RSTRING_PTR(tmp);                                            \
      for (long i = 0; i < n; i++) {                                           \
        MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(rb_ary_entry(value, i)));  \
        memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
      }                                                                        \
      rb_str_set_len(tmp, (long)cnt);                                          \
      if (bio->kind == LIBBIN_IO_GENERIC)                                      \
        libbin_io_write_ruby_str(bio, tmp);                                    \
      else                                                                     \
        libbin_io_write_bytes(bio, RSTRING_PTR(tmp), cnt);                     \
      RB_GC_GUARD(tmp);                                                        \
    }                                                                          \
  } else {                                                                     \
    MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(value));                       \
    libbin_io_write_bytes(bio, &v, sizeof(MAPPED_TYPE));                       \
  }                                                                            \
} while (0)

#define MAKE_DUMP_ENDIAN(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)        \
do {                                                                       \
  if (!output_big)                                                         \
    MAKE_DUMP_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT ## _ ## le ); \
  else                                                                     \
    MAKE_DUMP_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT ## _ ## be ); \
} while (0)

#define MAKE_DUMP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                         \
  (void)output_big;                                          \
  MAKE_DUMP_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT); \
} while (0)

/* dump(value, output, endian: nil, length: nil, parent: nil, index: nil) */
#define MAKE_TYPE_DUMP(CLASS, MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT, DUMP, NEED_ENDIAN) \
static void CLASS ## _dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) { \
  long n;                                                                            \
  if (length == sym_eof) {                                                           \
    Check_Type(value, T_ARRAY);                                                      \
    n = RARRAY_LEN(value);                                                           \
    if (n == 0)                                                                      \
      return;                                                                        \
  } else {                                                                           \
    n = RTEST(length) ? NUM2LONG(length) : 1;                                        \
    if (n < 0)                                                                       \
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n);                 \
    if (RTEST(length) && n == 0) {                                                   \
      Check_Type(value, T_ARRAY);                                                    \
      return;                                                                        \
    }                                                                                \
  }                                                                                  \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                      \
  DUMP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                                   \
}                                                                                    \
static VALUE CLASS ## _dump(int argc, VALUE* argv, VALUE self) {                     \
  (void)self;                                                                        \
  return libbin_scalar_dump_dispatch(argc, argv, NEED_ENDIAN, 0, CLASS ## _dump_fast); \
}

#define MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, SWAP_COND, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                                                         \
  if (RTEST(length)) {                                                                       \
    res = rb_ary_new_capa(n);                                                                \
    if (SWAP_COND) {                                                                         \
      if (cnt <= 256) {                                                                      \
        char sbuf[256];                                                                      \
        for (long i = 0; i < n; i++) {                                                       \
          MAPPED_TYPE elem;                                                                  \
          memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));         \
          rb_ary_push(res, RUBY_CONVERT(NATIVE_CONVERT(elem)));                              \
          elem = MAPPED_SWAP(elem);                                                          \
          memcpy(sbuf + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));        \
        }                                                                                    \
        libbin_io_write_bytes(out_io, sbuf, cnt);                                            \
      } else if (out_io->kind != LIBBIN_IO_GENERIC &&                                        \
                 in_io->io != out_io->io &&                                                  \
                 (NIL_P(in_io->buf_str) || in_io->buf_str != out_io->buf_str)) {             \
        for (long i = 0; i < n; i++) {                                                       \
          MAPPED_TYPE elem;                                                                  \
          memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));         \
          rb_ary_push(res, RUBY_CONVERT(NATIVE_CONVERT(elem)));                              \
        }                                                                                    \
        if (in_io->kind == LIBBIN_IO_STRINGIO || in_io->kind == LIBBIN_IO_STRING)            \
          src = RSTRING_PTR(in_io->buf_str) + (in_io->pos - (ptrdiff_t)cnt);                 \
        else if (in_io->kind == LIBBIN_IO_GENERIC)                                           \
          src = RSTRING_PTR(guard);                                                          \
        char *dst = libbin_io_write_reserve_direct(out_io, cnt);                             \
        for (long i = 0; i < n; i++) {                                                       \
          MAPPED_TYPE elem;                                                                  \
          memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));         \
          elem = MAPPED_SWAP(elem);                                                          \
          memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));         \
        }                                                                                    \
      } else {                                                                               \
        VALUE out_str = rb_str_buf_new((long)cnt);                                           \
        char *dst = RSTRING_PTR(out_str);                                                    \
        for (long i = 0; i < n; i++) {                                                       \
          MAPPED_TYPE elem;                                                                  \
          memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));         \
          rb_ary_push(res, RUBY_CONVERT(NATIVE_CONVERT(elem)));                              \
          elem = MAPPED_SWAP(elem);                                                          \
          memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));         \
        }                                                                                    \
        rb_str_set_len(out_str, (long)cnt);                                                  \
        if (out_io->kind == LIBBIN_IO_GENERIC)                                               \
          libbin_io_write_ruby_str(out_io, out_str);                                         \
        else                                                                                 \
          libbin_io_write_bytes(out_io, RSTRING_PTR(out_str), cnt);                          \
        RB_GC_GUARD(out_str);                                                                \
      }                                                                                      \
    } else {                                                                                 \
      for (long i = 0; i < n; i++) {                                                         \
        MAPPED_TYPE elem;                                                                    \
        memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));           \
        rb_ary_push(res, RUBY_CONVERT(NATIVE_CONVERT(elem)));                                \
      }                                                                                      \
      if (out_io->kind == LIBBIN_IO_GENERIC && in_io->kind == LIBBIN_IO_GENERIC)             \
        libbin_io_write_ruby_str(out_io, guard);                                             \
      else                                                                                   \
        libbin_io_write_bytes(out_io, src, cnt);                                             \
    }                                                                                        \
  } else {                                                                                   \
    MAPPED_TYPE elem;                                                                        \
    memcpy(&elem, src, sizeof(MAPPED_TYPE));                                                 \
    res = RUBY_CONVERT(NATIVE_CONVERT(elem));                                                \
    if (SWAP_COND) {                                                                         \
      elem = MAPPED_SWAP(elem);                                                              \
      libbin_io_write_bytes(out_io, &elem, sizeof(MAPPED_TYPE));                             \
    } else if (out_io->kind == LIBBIN_IO_GENERIC && in_io->kind == LIBBIN_IO_GENERIC) {      \
      libbin_io_write_ruby_str(out_io, guard);                                               \
    } else {                                                                                 \
      libbin_io_write_bytes(out_io, &elem, sizeof(MAPPED_TYPE));                             \
    }                                                                                        \
  }                                                                                          \
} while (0)

#define MAKE_CONVERT_ENDIAN(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT)              \
do {                                                                                             \
  if (!input_big)                                                                                \
    MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, output_big, RUBY_CONVERT, NATIVE_CONVERT ## _ ## le ); \
  else                                                                                           \
    MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, !output_big, RUBY_CONVERT, NATIVE_CONVERT ## _ ## be ); \
} while (0)

#define MAKE_CONVERT(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                                         \
  (void)input_big;                                                           \
  (void)output_big;                                                          \
  MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, 0, RUBY_CONVERT, NATIVE_CONVERT); \
} while (0)

/* convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil) */
#define MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT, CONVERT, NEED_ENDIAN) \
static VALUE CLASS ## _convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) { \
  long n = 0;                                                                                     \
  VALUE guard = Qnil;                                                                             \
  const char *src = libbin_read_scalar_data(in_io, sizeof(MAPPED_TYPE), length, &n, &guard);      \
  if (RTEST(length) && n == 0)                                                                    \
    return rb_ary_new_capa(0);                                                                    \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                                   \
  VALUE res;                                                                                      \
  CONVERT(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT);                                \
  RB_GC_GUARD(guard);                                                                             \
  return res;                                                                                     \
}                                                                                                 \
static VALUE CLASS ## _convert(int argc, VALUE* argv, VALUE self) {                               \
  (void)self;                                                                                     \
  return libbin_scalar_convert_dispatch(argc, argv, NEED_ENDIAN, 0, CLASS ## _convert_fast);      \
}

#define MAKE_CLASS_DEFINE(CLASS_NAME, CLASS, KIND)                            \
static void define_ ## CLASS(void) {                                          \
  CLASS = rb_define_class_under(cStructure, #CLASS_NAME, cScalar);            \
  rb_define_singleton_method(CLASS, "align", CLASS ## _align, 0);             \
  rb_define_singleton_method(CLASS, "size", CLASS ## _size, -1);              \
  rb_define_singleton_method(CLASS, "shape", CLASS ## _shape, -1);            \
  rb_define_singleton_method(CLASS, "load", CLASS ## _load, -1);              \
  rb_define_singleton_method(CLASS, "dump", CLASS ## _dump, -1);              \
  rb_define_singleton_method(CLASS, "convert", CLASS ## _convert, -1);        \
  cScalar_classes[KIND] = CLASS;                                              \
  scalar_load_fns[KIND] = CLASS ## _load_fast;                                \
  scalar_dump_fns[KIND] = CLASS ## _dump_fast;                                \
  scalar_convert_fns[KIND] = CLASS ## _convert_fast;                          \
}

#define MAKE_STATIC_OBJECT(CLASS) \
static VALUE CLASS;

#define MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN, NEED_ENDIAN) \
  MAKE_STATIC_OBJECT(CLASS)                                                                                      \
  MAKE_TYPE_ALIGN(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_SIZE(CLASS, MAPPED_TYPE)                                                                             \
  MAKE_TYPE_SHAPE(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_LOAD(CLASS, MAPPED_TYPE, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_LOAD ## ENDIAN, NEED_ENDIAN)       \
  MAKE_TYPE_DUMP(CLASS, MAPPED_TYPE, RUBY_CONVERT_FROM, NATIVE_CONVERT_FROM, MAKE_DUMP ## ENDIAN, NEED_ENDIAN)   \
  MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_CONVERT ## ENDIAN, NEED_ENDIAN) \
  MAKE_CLASS_DEFINE(CLASS_NAME, CLASS, KIND)

#define MAKE_CLASS_TYPE_ENDIAN(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN, NEED_ENDIAN) \
  MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN, NEED_ENDIAN)

#define ENDIAN_little
#define ENDIAN_big
#define ENDIAN_nil _ENDIAN
#define ENDIAN_NEED_little 0
#define ENDIAN_NEED_big 0
#define ENDIAN_NEED_nil 1
#define ENDIAN_suffix_little _le
#define ENDIAN_suffix_big _be
#define ENDIAN_suffix_nil
#define ENDIAN_SUFFIX_little _LE
#define ENDIAN_SUFFIX_big _BE
#define ENDIAN_SUFFIX_nil

#define MAKE_ENDIAN(ENDIAN) ENDIAN_ ## ENDIAN
#define MAKE_ENDIAN_NEED(ENDIAN) ENDIAN_NEED_ ## ENDIAN
#define MAKE_ENDIAN_suffix(ENDIAN) ENDIAN_suffix_ ## ENDIAN
#define MAKE_ENDIAN_SUFFIX(ENDIAN) ENDIAN_SUFFIX_ ## ENDIAN
#define MAKE_CONVERT_NAME_SUFFIX_EX(NAME, SUFFIX) NAME ## SUFFIX
#define MAKE_CONVERT_NAME_SUFFIX(NAME, SUFFIX) MAKE_CONVERT_NAME_SUFFIX_EX(NAME, SUFFIX)
#define MAKE_CONVERT_NAME_MAKE_SUFFIX(NAME, ENDIAN, MAKE_SUFFIX) MAKE_CONVERT_NAME_SUFFIX(NAME, MAKE_SUFFIX(ENDIAN))
#define MAKE_CLASS_NAME(CLASS_NAME, ENDIAN) MAKE_CONVERT_NAME_MAKE_SUFFIX(CLASS_NAME, ENDIAN, MAKE_ENDIAN_SUFFIX)
#define MAKE_C_CLASS_NAME(CLASS_NAME, ENDIAN) MAKE_CONVERT_NAME_MAKE_SUFFIX(c ## CLASS_NAME, ENDIAN, MAKE_ENDIAN_SUFFIX)
#define MAKE_KIND_NAME(KIND_PREFIX, ENDIAN) MAKE_CONVERT_NAME_MAKE_SUFFIX(SCALAR_ ## KIND_PREFIX, ENDIAN, MAKE_ENDIAN_SUFFIX)
#define MAKE_CONVERT_NAME(NAME, ENDIAN) MAKE_CONVERT_NAME_MAKE_SUFFIX(NAME, ENDIAN, MAKE_ENDIAN_suffix)

#define MAKE_CLASS(CLASS_NAME, KIND_PREFIX, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_CLASS_TYPE_ENDIAN(MAKE_CLASS_NAME(CLASS_NAME, ENDIAN),            \
                         MAKE_C_CLASS_NAME(CLASS_NAME, ENDIAN),          \
                         MAKE_KIND_NAME(KIND_PREFIX, ENDIAN),            \
                         uint ## SIZE ## _t,                             \
                         bswap_uint ## SIZE,                             \
                         RUBY_CONVERT_TO,                                \
                         RUBY_CONVERT_FROM,                              \
                         MAKE_CONVERT_NAME(NATIVE_CONVERT_TO, ENDIAN),   \
                         MAKE_CONVERT_NAME(NATIVE_CONVERT_FROM, ENDIAN), \
                         MAKE_ENDIAN(ENDIAN),                            \
                         MAKE_ENDIAN_NEED(ENDIAN))

#define MAKE_CLASSES(CLASS_NAME, KIND_PREFIX, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM) \
  MAKE_CLASS(CLASS_NAME, KIND_PREFIX, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, nil)    \
  MAKE_CLASS(CLASS_NAME, KIND_PREFIX, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, little) \
  MAKE_CLASS(CLASS_NAME, KIND_PREFIX, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, big)

#define MAKE_CALL_DEFINE(CLASS_NAME) \
do {                                 \
  define_ ## CLASS_NAME();           \
} while (0)

#define MAKE_CALL_DEFINE_EX(CLASS_NAME) \
  MAKE_CALL_DEFINE(CLASS_NAME)

#define MAKE_CALL_DEFINES(CLASS_NAME)                         \
do {                                                          \
  MAKE_CALL_DEFINE_EX(MAKE_C_CLASS_NAME(CLASS_NAME, nil));    \
  MAKE_CALL_DEFINE_EX(MAKE_C_CLASS_NAME(CLASS_NAME, little)); \
  MAKE_CALL_DEFINE_EX(MAKE_C_CLASS_NAME(CLASS_NAME, big));    \
} while (0)

static inline double half_to_float_le(uint16_t val) {
  val = unpack_half_le(val);
  return half_to_double(val);
}

static inline double half_to_float_be(uint16_t val) {
  val = unpack_half_be(val);
  return half_to_double(val);
}

static inline uint16_t float_to_half_le(double d) {
  uint16_t res = half_from_double(d);
  return pack_half_le(res);
}

static inline uint16_t float_to_half_be(double d) {
  uint16_t res = half_from_double(d);
  return pack_half_be(res);
}

MAKE_CLASSES(Half, HALF, 16, DBL2NUM, NUM2DBL, half_to_float, float_to_half)

static inline double pghalf_to_float_le(uint16_t val) {
  val = unpack_pghalf_le(val);
  return pghalf_to_double(val);
}

static inline double pghalf_to_float_be(uint16_t val) {
  val = unpack_pghalf_be(val);
  return pghalf_to_double(val);
}

static inline uint16_t float_to_pghalf_le(double d) {
  uint16_t res = pghalf_from_double(d);
  return pack_pghalf_le(res);
}

static inline uint16_t float_to_pghalf_be(double d) {
  uint16_t res = pghalf_from_double(d);
  return pack_pghalf_be(res);
}

MAKE_CLASSES(PGHalf, PGHALF, 16, DBL2NUM, NUM2DBL, pghalf_to_float, float_to_pghalf)

static inline int8_t num2int8(VALUE val) {
  long v = NUM2LONG(val);
  if (v < INT8_MIN)
    rb_raise(rb_eRangeError, "integer %ld too small to convert to `int8_t'", v);
  if (v > INT8_MAX)
    rb_raise(rb_eRangeError, "integer %ld too big to convert to `int8_t'", v);
  return (int8_t)v;
}

static inline uint8_t num2uint8(VALUE val) {
  long v = NUM2LONG(val);
  if (v < INT8_MIN)
    rb_raise(rb_eRangeError, "integer %ld too small to convert to `uint8_t'", v);
  if (v > UINT8_MAX)
    rb_raise(rb_eRangeError, "integer %ld too big to convert to `uint8_t'", v);
  return (uint8_t)v;
}

MAKE_CLASSES(Int8, INT8, 8, INT2FIX, num2int8, unpack_int8, pack_int8)
MAKE_CLASSES(UInt8, UINT8, 8, INT2FIX, num2uint8, unpack_uint8, pack_uint8)
MAKE_CLASSES(Int16, INT16, 16, INT2FIX, NUM2SHORT, unpack_int16, pack_int16)
MAKE_CLASSES(UInt16, UINT16, 16, USHORT2NUM, NUM2USHORT, unpack_uint16, pack_uint16)
MAKE_CLASSES(Int32, INT32, 32, INT2NUM, NUM2INT, unpack_int32, pack_int32)
MAKE_CLASSES(UInt32, UINT32, 32, UINT2NUM, NUM2UINT, unpack_uint32, pack_uint32)
MAKE_CLASSES(Int64, INT64, 64, LL2NUM, NUM2LL, unpack_int64, pack_int64)
MAKE_CLASSES(UInt64, UINT64, 64, ULL2NUM, NUM2ULL, unpack_uint64, pack_uint64)
MAKE_CLASSES(Flt, FLT, 32, DBL2NUM, NUM2DBL, unpack_float, pack_float)
MAKE_CLASSES(Double, DOUBLE, 64, DBL2NUM, NUM2DBL, unpack_double, pack_double)

static VALUE cStr;

static VALUE cStr_align(VALUE self) {
  (void)self;
  return INT2FIX(sizeof(char));
}

static VALUE cStr_size(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, length, parent, index;
  libbin_extract_size_kwargs(argc, argv, &value, &previous_offset, &length, &parent, &index);
  (void)previous_offset; (void)parent; (void)index;
  if (RTEST(length) && length != sym_eof) {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    return length;
  }
  return rb_funcall(value, id_bytesize, 0);
}

static VALUE cStr_shape(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, kind, length, parent, index;
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index);
  (void)parent; (void)index;
  if (NIL_P(length) || length == sym_eof) {
    Check_Type(value, T_STRING);
    VALUE args[] = { previous_offset, LL2NUM(NUM2LL(previous_offset) - 1 + RSTRING_LEN(value)) };
    return rb_class_new_instance(2, args, kind);
  } else {
    long long len = NUM2LL(length);
    if (len < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %lld", len);
    VALUE args[] = { previous_offset, LL2NUM(NUM2LL(previous_offset) - 1 + len) };
    return rb_class_new_instance(2, args, kind);
  }
}

static inline VALUE libbin_io_read_ruby_str(libbin_io_t *bio, long l, VALUE length) {
  libbin_io_check_generic_limit(bio, (size_t)l);
  VALUE str = rb_funcall(bio->io, id_read, 1, length);
  if (NIL_P(str) || RSTRING_LEN(str) < l)
    rb_raise(eLibBinEOFError,
      "could not read enough data: got %ld needed %zu",
      NIL_P(str) ? 0L : RSTRING_LEN(str), (size_t)l);
  if (bio->non_seekable)
    bio->pos += (ptrdiff_t)l;
  return str;
}

static VALUE cStr_load_fast(libbin_io_t *bio, int input_big, VALUE length) {
  (void)input_big;
  if (NIL_P(length))
    return libbin_io_readline_nul(bio);
  if (length == sym_eof)
    return libbin_io_read_to_eof(bio);
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
  if (bio->kind == LIBBIN_IO_GENERIC)
    return libbin_io_read_ruby_str(bio, l, length);
  VALUE guard = Qnil;
  const char *src = libbin_io_read_bytes(bio, (size_t)l, &guard);
  VALUE res = rb_str_new(src, l);
  RB_GC_GUARD(guard);
  return res;
}

static VALUE cStr_load(int argc, VALUE* argv, VALUE self) {
  (void)self;
  return libbin_scalar_load_dispatch(argc, argv, 0, 0, cStr_load_fast);
}

static void cStr_dump_fixed(VALUE value, libbin_io_t *bio, long l) {
  long vl = RSTRING_LEN(value);
  if (bio->kind == LIBBIN_IO_GENERIC) {
    VALUE str;
    if (vl > l)
      str = rb_str_new(RSTRING_PTR(value), l);
    else if (vl == l)
      str = value;
    else {
      str = rb_str_buf_new(l);
      rb_str_cat(str, RSTRING_PTR(value), vl);
      rb_str_resize(str, l);
      memset(RSTRING_PTR(str) + vl, 0, (size_t)(l - vl));
    }
    libbin_io_write_ruby_str(bio, str);
  } else {
    long copy_len = vl > l ? l : vl;
    libbin_io_write_bytes(bio, RSTRING_PTR(value), (size_t)copy_len);
    if (l > copy_len)
      libbin_io_write_zeros(bio, (size_t)(l - copy_len));
  }
}

static void cStr_dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) {
  (void)output_big;
  Check_Type(value, T_STRING);
  if (NIL_P(length) || length == sym_eof) {
    libbin_io_write_ruby_str(bio, value);
    return;
  }
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
  cStr_dump_fixed(value, bio, l);
}

static VALUE cStr_dump(int argc, VALUE* argv, VALUE self) {
  (void)self;
  return libbin_scalar_dump_dispatch(argc, argv, 0, 0, cStr_dump_fast);
}

static VALUE cStr_convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  (void)input_big;
  (void)output_big;
  VALUE str = cStr_load_fast(in_io, 0, length);
  libbin_io_write_ruby_str(out_io, str);
  return str;
}

static VALUE cStr_convert(int argc, VALUE* argv, VALUE self) {
  (void)self;
  return libbin_scalar_convert_dispatch(argc, argv, 0, 0, cStr_convert_fast);
}

static void define_cStr(void) {
  cStr = rb_define_class_under(cStructure, "Str", cScalar);
  rb_define_singleton_method(cStr, "align", cStr_align, 0);
  rb_define_singleton_method(cStr, "size", cStr_size, -1);
  rb_define_singleton_method(cStr, "shape", cStr_shape, -1);
  rb_define_singleton_method(cStr, "load", cStr_load, -1);
  rb_define_singleton_method(cStr, "dump", cStr_dump, -1);
  rb_define_singleton_method(cStr, "convert", cStr_convert, -1);
  cScalar_classes[SCALAR_STR] = cStr;
  scalar_load_fns[SCALAR_STR] = cStr_load_fast;
  scalar_dump_fns[SCALAR_STR] = cStr_dump_fast;
  scalar_convert_fns[SCALAR_STR] = cStr_convert_fast;
}

/* ZStr: NUL-terminated / NUL-trimmed C string */
static VALUE cZStr;

static VALUE cZStr_align(VALUE self) {
  (void)self;
  return INT2FIX(1);
}

static VALUE cZStr_size(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, length, parent, index;
  libbin_extract_size_kwargs(argc, argv, &value, &previous_offset, &length, &parent, &index);
  (void)previous_offset; (void)parent; (void)index;
  if (length == sym_eof) {
    Check_Type(value, T_STRING);
    return LONG2NUM(RSTRING_LEN(value));
  }
  if (RTEST(length)) {
    long n = NUM2LONG(length);
    if (n < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n);
    return length;
  }
  Check_Type(value, T_STRING);
  return LONG2NUM(RSTRING_LEN(value) + 1);
}

static VALUE cZStr_shape(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, kind, length, parent, index;
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index);
  (void)parent; (void)index;
  if (NIL_P(length)) {
    Check_Type(value, T_STRING);
    VALUE args[] = { previous_offset, LL2NUM(NUM2LL(previous_offset) + RSTRING_LEN(value)) };
    return rb_class_new_instance(2, args, kind);
  }
  if (length == sym_eof) {
    Check_Type(value, T_STRING);
    VALUE args[] = { previous_offset, LL2NUM(NUM2LL(previous_offset) - 1 + RSTRING_LEN(value)) };
    return rb_class_new_instance(2, args, kind);
  }
  long long len = NUM2LL(length);
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %lld", len);
  VALUE args[] = { previous_offset, LL2NUM(NUM2LL(previous_offset) - 1 + len) };
  return rb_class_new_instance(2, args, kind);
}

static inline VALUE cZStr_trim_trailing_nul(VALUE str) {
  long slen = RSTRING_LEN(str);
  if (slen > 0 && RSTRING_PTR(str)[slen - 1] == '\0')
    rb_str_resize(str, slen - 1);
  return str;
}

static inline VALUE cZStr_slice_at_first_nul(VALUE str) {
  long l = RSTRING_LEN(str);
  const char *ptr = RSTRING_PTR(str);
  const char *nul = (const char *)memchr(ptr, '\0', (size_t)l);
  if (nul)
    return rb_str_new(ptr, (long)(nul - ptr));
  return str;
}

static VALUE cZStr_load_fast(libbin_io_t *bio, int input_big, VALUE length) {
  (void)input_big;
  if (NIL_P(length))
    return cZStr_trim_trailing_nul(libbin_io_readline_nul(bio));
  if (length == sym_eof)
    return cZStr_slice_at_first_nul(libbin_io_read_to_eof(bio));
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
  if (bio->kind == LIBBIN_IO_GENERIC)
    return cZStr_slice_at_first_nul(libbin_io_read_ruby_str(bio, l, length));
  VALUE guard = Qnil;
  const char *src = libbin_io_read_bytes(bio, (size_t)l, &guard);
  const char *nul = (const char *)memchr(src, '\0', (size_t)l);
  long keep = nul ? (long)(nul - src) : l;
  VALUE res = rb_str_new(src, keep);
  RB_GC_GUARD(guard);
  return res;
}

static VALUE cZStr_load(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_load_dispatch(argc, argv, 0, 0, cZStr_load_fast);
}

static void cZStr_dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) {
  (void)output_big;
  Check_Type(value, T_STRING);
  if (length == sym_eof) {
    libbin_io_write_ruby_str(bio, value);
    return;
  }
  if (NIL_P(length)) {
    long vl = RSTRING_LEN(value);
    if (bio->kind == LIBBIN_IO_GENERIC) {
      VALUE tmp = rb_str_buf_new(vl + 1);
      rb_str_cat(tmp, RSTRING_PTR(value), vl);
      rb_str_cat(tmp, "\0", 1);
      libbin_io_write_ruby_str(bio, tmp);
      RB_GC_GUARD(tmp);
    } else {
      libbin_io_write_bytes(bio, RSTRING_PTR(value), (size_t)vl);
      libbin_io_write_zeros(bio, 1);
    }
    return;
  }
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
  cStr_dump_fixed(value, bio, l);
}

static VALUE cZStr_dump(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_dump_dispatch(argc, argv, 0, 0, cZStr_dump_fast);
}

static VALUE cZStr_convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  (void)input_big;
  (void)output_big;
  if (NIL_P(length)) {
    VALUE raw = libbin_io_readline_nul(in_io);
    libbin_io_write_ruby_str(out_io, raw);
    return cZStr_trim_trailing_nul(raw);
  }
  VALUE raw = cStr_load_fast(in_io, 0, length);
  libbin_io_write_ruby_str(out_io, raw);
  return cZStr_slice_at_first_nul(raw);
}

static VALUE cZStr_convert(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_convert_dispatch(argc, argv, 0, 0, cZStr_convert_fast);
}

static void define_cZStr(void) {
  cZStr = rb_define_class_under(cStructure, "ZStr", cScalar);
  rb_define_singleton_method(cZStr, "align", cZStr_align, 0);
  rb_define_singleton_method(cZStr, "size", cZStr_size, -1);
  rb_define_singleton_method(cZStr, "shape", cZStr_shape, -1);
  rb_define_singleton_method(cZStr, "load", cZStr_load, -1);
  rb_define_singleton_method(cZStr, "dump", cZStr_dump, -1);
  rb_define_singleton_method(cZStr, "convert", cZStr_convert, -1);
  cScalar_classes[SCALAR_ZSTR] = cZStr;
  scalar_load_fns[SCALAR_ZSTR] = cZStr_load_fast;
  scalar_dump_fns[SCALAR_ZSTR] = cZStr_dump_fast;
  scalar_convert_fns[SCALAR_ZSTR] = cZStr_convert_fast;
}

void libbin_copy_bytes(libbin_io_t *in_io, libbin_io_t *out_io, size_t cnt) {
  size_t remaining = cnt;
  while (remaining > 0) {
    size_t chunk = remaining > 8192 ? 8192 : remaining;
    VALUE guard = Qnil;
    const char *src = libbin_io_read_bytes(in_io, chunk, &guard);
    if (out_io->kind == LIBBIN_IO_GENERIC && in_io->kind == LIBBIN_IO_GENERIC &&
        !NIL_P(guard) && RB_TYPE_P(guard, T_STRING) && (size_t)RSTRING_LEN(guard) == chunk)
      libbin_io_write_ruby_str(out_io, guard);
    else
      libbin_io_write_bytes(out_io, src, chunk);
    RB_GC_GUARD(guard);
    remaining -= chunk;
  }
}

static inline VALUE libbin_make_padding_shape(VALUE kind, VALUE start_val, VALUE end_val) {
  VALUE shape_klass = kind;
  if (shape_klass == cDataShape && rb_const_defined(cDataShape, id_Padding))
    shape_klass = rb_const_get(cDataShape, id_Padding);
  VALUE args[] = { start_val, end_val };
  return rb_class_new_instance(2, args, shape_klass);
}

static inline uint8_t libbin_fill_byte_for_class(VALUE self) {
  VALUE fill_val = rb_attr_get(self, id_fill);
  if (NIL_P(fill_val))
    return 0;
  return (uint8_t)(NUM2INT(fill_val) & 0xff);
}

/* Skip: anonymous fixed-byte padding directive */
static VALUE cSkip;

static VALUE cSkip_align(VALUE self) {
  (void)self;
  return INT2FIX(1);
}

static VALUE cSkip_size(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, length, parent, index;
  libbin_extract_size_kwargs(argc, argv, &value, &previous_offset, &length, &parent, &index);
  (void)value; (void)previous_offset; (void)parent; (void)index;
  if (length == sym_eof)
    rb_raise(rb_eArgError, "Skip does not support length: :eof");
  if (RTEST(length)) {
    long long len = NUM2LL(length);
    if (len < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %lld", len);
    return length;
  }
  return INT2FIX(0);
}

static VALUE cSkip_shape(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, kind, length, parent, index;
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index);
  (void)value; (void)parent; (void)index;
  if (length == sym_eof)
    rb_raise(rb_eArgError, "Skip does not support length: :eof");
  long long len = RTEST(length) ? NUM2LL(length) : 0;
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %lld", len);
  if (len == 0)
    return Qnil;
  ptrdiff_t pos = NUM2LL(previous_offset);
  return libbin_make_padding_shape(kind, previous_offset, LL2NUM(pos + (ptrdiff_t)len - 1));
}

static VALUE cSkip_load_fast(libbin_io_t *bio, int input_big, VALUE length) {
  (void)input_big;
  long len = RTEST(length) ? NUM2LONG(length) : 0;
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", len);
  libbin_io_skip_read(bio, (size_t)len);
  return Qnil;
}

static VALUE cSkip_load(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_load_dispatch(argc, argv, 0, 0, cSkip_load_fast);
}

static void cSkip_dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) {
  (void)value;
  (void)output_big;
  long len = RTEST(length) ? NUM2LONG(length) : 0;
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", len);
  libbin_io_write_zeros(bio, (size_t)len);
}

static VALUE cSkip_dump(int argc, VALUE *argv, VALUE self) {
  VALUE value, output, endian, length, parent, index;
  libbin_extract_dump_kwargs(argc, argv, &value, &output, &endian, &length, &parent, &index);
  (void)value; (void)index;
  libbin_validate_endian_arg(endian);
  long len = RTEST(length) ? NUM2LONG(length) : 0;
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", len);
  uint8_t fill_byte = libbin_fill_byte_for_class(self);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    libbin_io_write_fill(&pctx->out_io, fill_byte, (size_t)len);
    libbin_ctx_sync_to_ruby(pctx);
    return Qnil;
  }
  libbin_io_t bio;
  libbin_io_init_standalone(&bio, output, 1);
  libbin_io_write_fill(&bio, fill_byte, (size_t)len);
  return Qnil;
}

static VALUE cSkip_convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  (void)input_big;
  (void)output_big;
  long len = RTEST(length) ? NUM2LONG(length) : 0;
  if (len < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", len);
  libbin_copy_bytes(in_io, out_io, (size_t)len);
  return Qnil;
}

static VALUE cSkip_convert(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_convert_dispatch(argc, argv, 0, 0, cSkip_convert_fast);
}

static void define_cSkip(void) {
  cSkip = rb_define_class_under(cStructure, "Skip", cScalar);
  rb_define_singleton_method(cSkip, "align", cSkip_align, 0);
  rb_define_singleton_method(cSkip, "size", cSkip_size, -1);
  rb_define_singleton_method(cSkip, "shape", cSkip_shape, -1);
  rb_define_singleton_method(cSkip, "load", cSkip_load, -1);
  rb_define_singleton_method(cSkip, "dump", cSkip_dump, -1);
  rb_define_singleton_method(cSkip, "convert", cSkip_convert, -1);
  cScalar_classes[SCALAR_SKIP] = cSkip;
  scalar_load_fns[SCALAR_SKIP] = cSkip_load_fast;
  scalar_dump_fns[SCALAR_SKIP] = cSkip_dump_fast;
  scalar_convert_fns[SCALAR_SKIP] = cSkip_convert_fast;
}

/* AlignTo: pad/skip current stream position to a power-of-2 boundary */
static VALUE cAlignTo;

static inline size_t libbin_validate_align_arg(VALUE length) {
  if (!RTEST(length))
    rb_raise(eLibBinAlignmentError, "alignment must be a power of 2");
  long long al = NUM2LL(length);
  if (al <= 0 || (al & (al - 1)) != 0)
    rb_raise(eLibBinAlignmentError, "alignment must be a power of 2");
  return (size_t)al;
}

static VALUE cAlignTo_align(VALUE self) {
  (void)self;
  return INT2FIX(1);
}

static VALUE cAlignTo_size(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, length, parent, index;
  libbin_extract_size_kwargs(argc, argv, &value, &previous_offset, &length, &parent, &index);
  (void)value; (void)parent; (void)index;
  size_t al = libbin_validate_align_arg(length);
  ptrdiff_t pos = NUM2LL(previous_offset);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  return ULL2NUM(pad);
}

static VALUE cAlignTo_shape(int argc, VALUE *argv, VALUE self) {
  (void)self;
  VALUE value, previous_offset, kind, length, parent, index;
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index);
  (void)value; (void)parent; (void)index;
  size_t al = libbin_validate_align_arg(length);
  ptrdiff_t pos = NUM2LL(previous_offset);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  if (pad == 0)
    return Qnil;
  return libbin_make_padding_shape(kind, previous_offset, LL2NUM(pos + (ptrdiff_t)pad - 1));
}

static VALUE cAlignTo_load_fast(libbin_io_t *bio, int input_big, VALUE length) {
  (void)input_big;
  size_t al = libbin_validate_align_arg(length);
  ptrdiff_t pos = libbin_io_tell(bio);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  if (pad > 0)
    libbin_io_skip_read(bio, pad);
  return Qnil;
}

static VALUE cAlignTo_load(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_load_dispatch(argc, argv, 0, 1, cAlignTo_load_fast);
}

static void cAlignTo_dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) {
  (void)value;
  (void)output_big;
  size_t al = libbin_validate_align_arg(length);
  ptrdiff_t pos = libbin_io_tell(bio);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  if (pad > 0)
    libbin_io_write_zeros(bio, pad);
}

static VALUE cAlignTo_dump(int argc, VALUE *argv, VALUE self) {
  VALUE value, output, endian, length, parent, index;
  libbin_extract_dump_kwargs(argc, argv, &value, &output, &endian, &length, &parent, &index);
  (void)value; (void)index;
  libbin_validate_endian_arg(endian);
  size_t al = libbin_validate_align_arg(length);
  uint8_t fill_byte = libbin_fill_byte_for_class(self);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    ptrdiff_t pos = libbin_io_tell(&pctx->out_io);
    size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
    if (pad > 0)
      libbin_io_write_fill(&pctx->out_io, fill_byte, pad);
    libbin_ctx_sync_to_ruby(pctx);
    return Qnil;
  }
  libbin_io_t bio;
  libbin_io_init(&bio, output, 1);
  ptrdiff_t pos = libbin_io_tell(&bio);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  if (pad > 0)
    libbin_io_write_fill(&bio, fill_byte, pad);
  libbin_io_sync_to_ruby(&bio);
  return Qnil;
}

static VALUE cAlignTo_convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  (void)input_big;
  (void)output_big;
  size_t al = libbin_validate_align_arg(length);
  ptrdiff_t pos = libbin_io_tell(in_io);
  size_t pad = (size_t)((-pos) & (ptrdiff_t)(al - 1));
  if (pad > 0)
    libbin_copy_bytes(in_io, out_io, pad);
  return Qnil;
}

static VALUE cAlignTo_convert(int argc, VALUE *argv, VALUE self) {
  (void)self;
  return libbin_scalar_convert_dispatch(argc, argv, 0, 1, cAlignTo_convert_fast);
}

static void define_cAlignTo(void) {
  cAlignTo = rb_define_class_under(cStructure, "AlignTo", cScalar);
  rb_define_singleton_method(cAlignTo, "align", cAlignTo_align, 0);
  rb_define_singleton_method(cAlignTo, "size", cAlignTo_size, -1);
  rb_define_singleton_method(cAlignTo, "shape", cAlignTo_shape, -1);
  rb_define_singleton_method(cAlignTo, "load", cAlignTo_load, -1);
  rb_define_singleton_method(cAlignTo, "dump", cAlignTo_dump, -1);
  rb_define_singleton_method(cAlignTo, "convert", cAlignTo_convert, -1);
  cScalar_classes[SCALAR_ALIGN_TO] = cAlignTo;
  scalar_load_fns[SCALAR_ALIGN_TO] = cAlignTo_load_fast;
  scalar_dump_fns[SCALAR_ALIGN_TO] = cAlignTo_dump_fast;
  scalar_convert_fns[SCALAR_ALIGN_TO] = cAlignTo_convert_fast;
}

libbin_scalar_kind_t libbin_lookup_scalar_kind(VALUE klass) {
  if (!RB_TYPE_P(klass, T_CLASS))
    return SCALAR_NONE;
  for (int i = 1; i < SCALAR_COUNT; i++) {
    if (cScalar_classes[i] == klass)
      return (libbin_scalar_kind_t)i;
  }
  return SCALAR_NONE;
}

size_t libbin_scalar_elem_size(libbin_scalar_kind_t kind) {
  switch (kind) {
    case SCALAR_INT8: case SCALAR_INT8_LE: case SCALAR_INT8_BE:
    case SCALAR_UINT8: case SCALAR_UINT8_LE: case SCALAR_UINT8_BE:
    case SCALAR_STR: case SCALAR_ZSTR: case SCALAR_SKIP:
      return 1;
    case SCALAR_HALF: case SCALAR_HALF_LE: case SCALAR_HALF_BE:
    case SCALAR_PGHALF: case SCALAR_PGHALF_LE: case SCALAR_PGHALF_BE:
    case SCALAR_INT16: case SCALAR_INT16_LE: case SCALAR_INT16_BE:
    case SCALAR_UINT16: case SCALAR_UINT16_LE: case SCALAR_UINT16_BE:
      return 2;
    case SCALAR_INT32: case SCALAR_INT32_LE: case SCALAR_INT32_BE:
    case SCALAR_UINT32: case SCALAR_UINT32_LE: case SCALAR_UINT32_BE:
    case SCALAR_FLT: case SCALAR_FLT_LE: case SCALAR_FLT_BE:
      return 4;
    case SCALAR_INT64: case SCALAR_INT64_LE: case SCALAR_INT64_BE:
    case SCALAR_UINT64: case SCALAR_UINT64_LE: case SCALAR_UINT64_BE:
    case SCALAR_DOUBLE: case SCALAR_DOUBLE_LE: case SCALAR_DOUBLE_BE:
      return 8;
    default:
      return 0;
  }
}

VALUE libbin_scalar_load_fast(libbin_scalar_kind_t kind, libbin_io_t *io, int input_big, VALUE length) {
  return scalar_load_fns[kind](io, input_big, length);
}

void libbin_scalar_dump_fast(libbin_scalar_kind_t kind, VALUE value, libbin_io_t *io, int output_big, VALUE length) {
  scalar_dump_fns[kind](value, io, output_big, length);
}

VALUE libbin_scalar_convert_fast(libbin_scalar_kind_t kind, libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  return scalar_convert_fns[kind](in_io, out_io, input_big, output_big, length);
}

void define_cScalar(void) {
  id_read = rb_intern("read");
  id_write = rb_intern("write");
  id_tell = rb_intern("tell");
  id_seek = rb_intern("seek");
  id_readline = rb_intern("readline");
  id_eof_p = rb_intern("eof?");
  id_bytesize = rb_intern("bytesize");
  id_default_endian = rb_intern("default_endian");
  id_kw_endian = rb_intern("endian");
  id_kw_input_endian = rb_intern("input_endian");
  id_kw_output_endian = rb_intern("output_endian");
  id_kw_length = rb_intern("length");
  id_kw_offset = rb_intern("offset");
  id_kw_limit = rb_intern("limit");
  id_kw_parent = rb_intern("parent");
  id_kw_index = rb_intern("index");
  id_kw_previous_offset = rb_intern("previous_offset");
  id_kw_kind = rb_intern("kind");
  id_string = rb_intern("string");
  id_pos = rb_intern("pos");
  id_pos_eq = rb_intern("pos=");
  id_closed_read_p = rb_intern("closed_read?");
  id_closed_write_p = rb_intern("closed_write?");
  id_StringIO = rb_intern("StringIO");
  id_fill = rb_intern("@fill");
  id_Padding = rb_intern("Padding");

  sym_eof = ID2SYM(rb_intern("eof"));
  rb_gc_register_mark_object(sym_eof);
  sym_little = ID2SYM(rb_intern("little"));
  rb_gc_register_mark_object(sym_little);
  sym_big = ID2SYM(rb_intern("big"));
  rb_gc_register_mark_object(sym_big);

  rb_str_nul = rb_obj_freeze(rb_str_new("", 1));
  rb_gc_register_mark_object(rb_str_nul);
#ifdef HAVE_RB_RACTOR_MAKE_SHAREABLE
  rb_ractor_make_shareable(rb_str_nul);
#endif

  if (rb_const_defined(rb_cObject, id_StringIO)) {
    cStringIO_cached = rb_const_get(rb_cObject, id_StringIO);
    rb_gc_register_mark_object(cStringIO_cached);
  }

  libbin_defining_scalars = 1;
  cScalar = rb_define_class_under(cStructure, "Scalar", rb_cObject);
  rb_define_singleton_method(cScalar, "always_align", cScalar_always_align, 0);
  rb_define_singleton_method(cScalar, "singleton_method_added", cScalar_singleton_method_added, 1);
  MAKE_CALL_DEFINES(Half);
  MAKE_CALL_DEFINES(PGHalf);
  MAKE_CALL_DEFINES(Int8);
  MAKE_CALL_DEFINES(UInt8);
  MAKE_CALL_DEFINES(Int16);
  MAKE_CALL_DEFINES(UInt16);
  MAKE_CALL_DEFINES(Int32);
  MAKE_CALL_DEFINES(UInt32);
  MAKE_CALL_DEFINES(Int64);
  MAKE_CALL_DEFINES(UInt64);
  MAKE_CALL_DEFINES(Flt);
  MAKE_CALL_DEFINES(Double);
  define_cStr();
  define_cZStr();
  define_cSkip();
  define_cAlignTo();
  libbin_defining_scalars = 0;
}
