#include <string.h>
#include "ruby.h"
#include "./libbin_c.h"

VALUE cDataShape;
VALUE cDataRange;
VALUE cScalar;

ID id_read, id_write, id_tell, id_seek, id_readline;
ID id_string, id_pos, id_pos_eq, id_closed_read_p, id_closed_write_p, id_StringIO;
ID id_default_big_p;
static ID id_bytesize;
VALUE rb_str_nul;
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

static VALUE cScalar_always_align(VALUE self) {
  (void)self;
  return Qfalse;
}

static VALUE cScalar_singleton_method_added(VALUE self, VALUE mid) {
  (void)self;
  (void)mid;
  if (!libbin_defining_scalars)
    libbin_scalar_overridden = 1;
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
  libbin_io_init_generic(bio, io, writable);
}

/* align() */
#define MAKE_TYPE_ALIGN(CLASS, MAPPED_TYPE) \
static VALUE CLASS ## _align(VALUE self) {  \
  (void)self;                               \
  return INT2FIX(sizeof(MAPPED_TYPE));      \
}

/* size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil) */
#define MAKE_TYPE_SIZE(CLASS, MAPPED_TYPE)                         \
static VALUE CLASS ## _size(int argc, VALUE* argv, VALUE self) {   \
  (void)self;                                                      \
  VALUE length;                                                    \
  rb_scan_args(argc, argv, "05", NULL, NULL, NULL, NULL, &length); \
  if (RTEST(length)) {                                             \
    long n = NUM2LONG(length);                                     \
    if (n < 0)                                                     \
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n); \
    return ULL2NUM(sizeof(MAPPED_TYPE) * (size_t)n);               \
  } else                                                           \
    return INT2FIX(sizeof(MAPPED_TYPE));                           \
}

/* shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil) */
#define MAKE_TYPE_SHAPE(CLASS, MAPPED_TYPE)                                                  \
static VALUE CLASS ## _shape(int argc, VALUE* argv, VALUE self) {                            \
  (void)self;                                                                                \
  VALUE previous_offset;                                                                     \
  VALUE kind;                                                                                \
  VALUE length;                                                                              \
  rb_scan_args(argc, argv, "06", NULL, &previous_offset, NULL, NULL, &kind, &length);        \
  if (NIL_P(previous_offset))                                                                \
    previous_offset = INT2FIX(0);                                                            \
  if (NIL_P(kind))                                                                           \
    kind = cDataShape;                                                                       \
  if (NIL_P(length))                                                                         \
    length = INT2FIX(1);                                                                     \
  long long len = NUM2LL(length);                                                            \
  if (len < 0)                                                                               \
    rb_raise(rb_eArgError, "length must be non-negative: %lld", len);                        \
  VALUE args[] = {  previous_offset,                                                         \
    LL2NUM(NUM2LL(previous_offset) - 1 + len * (ptrdiff_t)sizeof(MAPPED_TYPE)) };            \
  return rb_class_new_instance(2, args, kind);                                               \
}

#define MAKE_LOAD_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)              \
do {                                                                           \
  if (RTEST(length)) {                                                         \
    res = rb_ary_new_capa(n);                                                  \
    for (long i = 0; i < n; i++) {                                             \
      MAPPED_TYPE elem;                                                        \
      memcpy(&elem, data + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE)); \
      rb_ary_store(res, i, RUBY_CONVERT(NATIVE_CONVERT(elem)));                \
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

/* load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil) */
#define MAKE_TYPE_LOAD(CLASS, MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT, LOAD) \
static VALUE CLASS ## _load_fast(libbin_io_t *bio, int input_big, VALUE length) { \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                               \
  if (n < 0)                                                                   \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);             \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                \
  VALUE guard = Qnil;                                                          \
  const char *data = libbin_io_read_bytes(bio, cnt, &guard);                   \
  VALUE res;                                                                   \
  LOAD(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                             \
  RB_GC_GUARD(guard);                                                          \
  return res;                                                                  \
}                                                                              \
static VALUE CLASS ## _load(int argc, VALUE* argv, VALUE self) {               \
  (void)self;                                                                  \
  VALUE input;                                                                 \
  VALUE input_big;                                                             \
  VALUE length;                                                                \
  rb_scan_args(argc, argv, "14", &input, &input_big, NULL, NULL, &length);     \
  int ibig = RTEST(NIL_P(input_big) ? rb_funcall(mLibBin, id_default_big_p, 0) : input_big); \
  libbin_io_t bio;                                                             \
  libbin_io_init_standalone(&bio, input, 0);                                   \
  return CLASS ## _load_fast(&bio, ibig, length);                              \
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
      for (long i = 0; i < n; i++) {                                           \
        MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(rb_ary_entry(value, i)));  \
        memcpy(sbuf + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
      }                                                                        \
      libbin_io_write_bytes(bio, sbuf, cnt);                                   \
    } else {                                                                   \
      VALUE tmp = rb_str_buf_new((long)cnt);                                   \
      char *dst = RSTRING_PTR(tmp);                                            \
      for (long i = 0; i < n; i++) {                                           \
        MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(rb_ary_entry(value, i)));  \
        memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &v, sizeof(MAPPED_TYPE)); \
      }                                                                        \
      rb_str_set_len(tmp, (long)cnt);                                          \
      if (bio->kind == LIBBIN_IO_GENERIC)                                      \
        rb_funcall(bio->io, id_write, 1, tmp);                                 \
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

/* dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil) */
#define MAKE_TYPE_DUMP(CLASS, MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT, DUMP)       \
static void CLASS ## _dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) { \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                                     \
  if (n < 0)                                                                         \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);                   \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                      \
  DUMP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                                   \
}                                                                                    \
static VALUE CLASS ## _dump(int argc, VALUE* argv, VALUE self) {                     \
  (void)self;                                                                        \
  VALUE value;                                                                       \
  VALUE output;                                                                      \
  VALUE output_big;                                                                  \
  VALUE length;                                                                      \
  rb_scan_args(argc, argv, "24", &value, &output, &output_big, NULL, NULL, &length); \
  int obig = RTEST(NIL_P(output_big) ? rb_funcall(mLibBin, id_default_big_p, 0) : output_big); \
  libbin_io_t bio;                                                                   \
  libbin_io_init_standalone(&bio, output, 1);                                        \
  CLASS ## _dump_fast(value, &bio, obig, length);                                    \
  return Qnil;                                                                       \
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
          rb_ary_store(res, i, RUBY_CONVERT(NATIVE_CONVERT(elem)));                          \
          elem = MAPPED_SWAP(elem);                                                          \
          memcpy(sbuf + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));        \
        }                                                                                    \
        libbin_io_write_bytes(out_io, sbuf, cnt);                                            \
      } else {                                                                               \
        VALUE out_str = rb_str_buf_new((long)cnt);                                           \
        char *dst = RSTRING_PTR(out_str);                                                    \
        for (long i = 0; i < n; i++) {                                                       \
          MAPPED_TYPE elem;                                                                  \
          memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));         \
          rb_ary_store(res, i, RUBY_CONVERT(NATIVE_CONVERT(elem)));                          \
          elem = MAPPED_SWAP(elem);                                                          \
          memcpy(dst + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));         \
        }                                                                                    \
        rb_str_set_len(out_str, (long)cnt);                                                  \
        if (out_io->kind == LIBBIN_IO_GENERIC)                                               \
          rb_funcall(out_io->io, id_write, 1, out_str);                                      \
        else                                                                                 \
          libbin_io_write_bytes(out_io, RSTRING_PTR(out_str), cnt);                          \
        RB_GC_GUARD(out_str);                                                                \
      }                                                                                      \
    } else {                                                                                 \
      for (long i = 0; i < n; i++) {                                                         \
        MAPPED_TYPE elem;                                                                    \
        memcpy(&elem, src + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));           \
        rb_ary_store(res, i, RUBY_CONVERT(NATIVE_CONVERT(elem)));                            \
      }                                                                                      \
      if (out_io->kind == LIBBIN_IO_GENERIC && in_io->kind == LIBBIN_IO_GENERIC)             \
        rb_funcall(out_io->io, id_write, 1, guard);                                          \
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
      rb_funcall(out_io->io, id_write, 1, guard);                                            \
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

/* convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil) */
#define MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT, CONVERT) \
static VALUE CLASS ## _convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) { \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                                                  \
  if (n < 0)                                                                                      \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);                                \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                                   \
  VALUE guard = Qnil;                                                                             \
  const char *src = libbin_io_read_bytes(in_io, cnt, &guard);                                     \
  VALUE res;                                                                                      \
  CONVERT(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT);                                \
  RB_GC_GUARD(guard);                                                                             \
  return res;                                                                                     \
}                                                                                                 \
static VALUE CLASS ## _convert(int argc, VALUE* argv, VALUE self) {                               \
  (void)self;                                                                                     \
  VALUE input;                                                                                    \
  VALUE output;                                                                                   \
  VALUE input_big;                                                                                \
  VALUE output_big;                                                                               \
  VALUE length;                                                                                   \
  rb_scan_args(argc, argv, "25", &input, &output, &input_big, &output_big, NULL, NULL, &length);  \
  int ibig = RTEST(NIL_P(input_big) ? rb_funcall(mLibBin, id_default_big_p, 0) : input_big);      \
  int obig = NIL_P(output_big) ? !ibig : RTEST(output_big);                                       \
  libbin_io_t in_io, out_io;                                                                      \
  libbin_io_init_standalone(&in_io, input, 0);                                                    \
  libbin_io_init_standalone(&out_io, output, 1);                                                  \
  return CLASS ## _convert_fast(&in_io, &out_io, ibig, obig, length);                             \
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

#define MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_STATIC_OBJECT(CLASS)                                                                                      \
  MAKE_TYPE_ALIGN(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_SIZE(CLASS, MAPPED_TYPE)                                                                             \
  MAKE_TYPE_SHAPE(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_LOAD(CLASS, MAPPED_TYPE, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_LOAD ## ENDIAN)                    \
  MAKE_TYPE_DUMP(CLASS, MAPPED_TYPE, RUBY_CONVERT_FROM, NATIVE_CONVERT_FROM, MAKE_DUMP ## ENDIAN)                \
  MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_CONVERT ## ENDIAN) \
  MAKE_CLASS_DEFINE(CLASS_NAME, CLASS, KIND)

#define MAKE_CLASS_TYPE_ENDIAN(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, KIND, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN)

#define ENDIAN_little
#define ENDIAN_big
#define ENDIAN_nil _ENDIAN
#define ENDIAN_suffix_little _le
#define ENDIAN_suffix_big _be
#define ENDIAN_suffix_nil
#define ENDIAN_SUFFIX_little _LE
#define ENDIAN_SUFFIX_big _BE
#define ENDIAN_SUFFIX_nil

#define MAKE_ENDIAN(ENDIAN) ENDIAN_ ## ENDIAN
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
                         MAKE_ENDIAN(ENDIAN))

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
  VALUE value;
  VALUE length;
  rb_scan_args(argc, argv, "14", &value, NULL, NULL, NULL, &length);
  if (RTEST(length))
    return length;
  else
    return rb_funcall(value, id_bytesize, 0);
}

static VALUE cStr_shape(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE value;
  VALUE previous_offset;
  VALUE kind;
  VALUE length;
  rb_scan_args(argc, argv, "15", &value, &previous_offset, NULL, NULL, &kind, &length);
  if (NIL_P(previous_offset))
    previous_offset = INT2FIX(0);
  if (NIL_P(kind))
    kind = cDataShape;
  if (NIL_P(length)) {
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

static VALUE cStr_load_fast(libbin_io_t *bio, int input_big, VALUE length) {
  (void)input_big;
  if (NIL_P(length))
    return libbin_io_readline_nul(bio);
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
  if (bio->kind == LIBBIN_IO_GENERIC) {
    VALUE str = rb_funcall(bio->io, id_read, 1, length);
    if (NIL_P(str) || RSTRING_LEN(str) < l)
      rb_raise(rb_eRuntimeError,
        "could not read enough data: got %ld needed %zu",
        NIL_P(str) ? 0L : RSTRING_LEN(str), (size_t)l);
    return str;
  }
  VALUE guard = Qnil;
  const char *src = libbin_io_read_bytes(bio, (size_t)l, &guard);
  VALUE res = rb_str_new(src, l);
  RB_GC_GUARD(guard);
  return res;
}

static VALUE cStr_load(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE input;
  VALUE length;
  rb_scan_args(argc, argv, "14", &input, NULL, NULL, NULL, &length);
  libbin_io_t bio;
  libbin_io_init_standalone(&bio, input, 0);
  return cStr_load_fast(&bio, 0, length);
}

static void cStr_dump_fast(VALUE value, libbin_io_t *bio, int output_big, VALUE length) {
  (void)output_big;
  Check_Type(value, T_STRING);
  if (NIL_P(length)) {
    if (bio->kind == LIBBIN_IO_GENERIC)
      rb_funcall(bio->io, id_write, 1, value);
    else
      libbin_io_write_bytes(bio, RSTRING_PTR(value), (size_t)RSTRING_LEN(value));
    return;
  }
  long l = NUM2LONG(length);
  if (l < 0)
    rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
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
    rb_funcall(bio->io, id_write, 1, str);
  } else {
    long copy_len = vl > l ? l : vl;
    libbin_io_write_bytes(bio, RSTRING_PTR(value), (size_t)copy_len);
    if (l > copy_len)
      libbin_io_write_zeros(bio, (size_t)(l - copy_len));
  }
}

static VALUE cStr_dump(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE value;
  VALUE output;
  VALUE length;
  rb_scan_args(argc, argv, "24", &value, &output, NULL, NULL, NULL, &length);
  libbin_io_t bio;
  libbin_io_init_standalone(&bio, output, 1);
  cStr_dump_fast(value, &bio, 0, length);
  return Qnil;
}

static VALUE cStr_convert_fast(libbin_io_t *in_io, libbin_io_t *out_io, int input_big, int output_big, VALUE length) {
  (void)input_big;
  (void)output_big;
  VALUE str = cStr_load_fast(in_io, 0, length);
  if (out_io->kind == LIBBIN_IO_GENERIC)
    rb_funcall(out_io->io, id_write, 1, str);
  else
    libbin_io_write_bytes(out_io, RSTRING_PTR(str), (size_t)RSTRING_LEN(str));
  return str;
}

static VALUE cStr_convert(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE input;
  VALUE output;
  VALUE length;
  rb_scan_args(argc, argv, "25", &input, &output, NULL, NULL, NULL, NULL, &length);
  libbin_io_t in_io, out_io;
  libbin_io_init_standalone(&in_io, input, 0);
  libbin_io_init_standalone(&out_io, output, 1);
  return cStr_convert_fast(&in_io, &out_io, 0, 0, length);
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

libbin_scalar_kind_t libbin_lookup_scalar_kind(VALUE klass) {
  if (!RB_TYPE_P(klass, T_CLASS))
    return SCALAR_NONE;
  for (int i = 1; i < SCALAR_COUNT; i++) {
    if (cScalar_classes[i] == klass)
      return (libbin_scalar_kind_t)i;
  }
  return SCALAR_NONE;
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
  id_bytesize = rb_intern("bytesize");
  id_default_big_p = rb_intern("default_big?");
  id_string = rb_intern("string");
  id_pos = rb_intern("pos");
  id_pos_eq = rb_intern("pos=");
  id_closed_read_p = rb_intern("closed_read?");
  id_closed_write_p = rb_intern("closed_write?");
  id_StringIO = rb_intern("StringIO");

  rb_str_nul = rb_obj_freeze(rb_str_new("", 1));
  rb_gc_register_mark_object(rb_str_nul);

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
  libbin_defining_scalars = 0;
}
