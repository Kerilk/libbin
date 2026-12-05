#include <string.h>
#include "ruby.h"
#include "./libbin_c.h"

VALUE cDataShape;
VALUE cDataRange;
VALUE cScalar;

static ID id_read, id_write;

static VALUE cScalar_always_align(VALUE self) {
  (void)self;
  return Qfalse;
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
  if (NIL_P(input_big))                                                    \
    input_big = rb_funcall(mLibBin, rb_intern("default_big?"), 0);         \
  unsigned little = RTEST(input_big) ? 0 : 1;                              \
  if (little)                                                              \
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
static VALUE CLASS ## _load(int argc, VALUE* argv, VALUE self) {               \
  (void)self;                                                                  \
  VALUE input;                                                                 \
  VALUE input_big;                                                             \
  VALUE length;                                                                \
  rb_scan_args(argc, argv, "14", &input, &input_big, NULL, NULL, &length);     \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                               \
  if (n < 0)                                                                   \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);             \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                \
  VALUE res;                                                                   \
  VALUE str = rb_funcall(input, id_read, 1, ULL2NUM(cnt));                     \
  if (NIL_P(str) || (size_t)RSTRING_LEN(str) < cnt)                            \
    rb_raise(rb_eRuntimeError,                                                 \
        "could not read enough data: got %ld needed %zu",                      \
        NIL_P(str) ? 0L : RSTRING_LEN(str), cnt);                              \
  const char *data = RSTRING_PTR(str);                                         \
  LOAD(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                             \
  RB_GC_GUARD(str);                                                            \
  return res;                                                                  \
}

#define MAKE_DUMP_LOOP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)           \
do {                                                                        \
  if (RTEST(length)) {                                                      \
    Check_Type(value, T_ARRAY);                                             \
    if (RARRAY_LEN(value) < n)                                              \
      rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", \
          RARRAY_LEN(value), n);                                            \
    for (long i = 0; i < n; i++) {                                          \
      MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(rb_ary_entry(value, i))); \
      rb_str_cat(str, (char *)&v, sizeof(MAPPED_TYPE));                     \
    }                                                                       \
  } else {                                                                  \
    MAPPED_TYPE v = NATIVE_CONVERT(RUBY_CONVERT(value));                    \
    rb_str_cat(str, (char *)&v, sizeof(MAPPED_TYPE));                       \
  }                                                                         \
} while (0)

#define MAKE_DUMP_ENDIAN(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT)        \
do {                                                                       \
  if (NIL_P(output_big))                                                   \
    output_big = rb_funcall(mLibBin, rb_intern("default_big?"), 0);        \
  unsigned little = RTEST(output_big) ? 0 : 1;                             \
  if (little)                                                              \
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
static VALUE CLASS ## _dump(int argc, VALUE* argv, VALUE self) {                     \
  (void)self;                                                                        \
  VALUE value;                                                                       \
  VALUE output;                                                                      \
  VALUE output_big;                                                                  \
  VALUE length;                                                                      \
  rb_scan_args(argc, argv, "24", &value, &output, &output_big, NULL, NULL, &length); \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                                     \
  if (n < 0)                                                                         \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);                   \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                      \
  VALUE str = rb_str_buf_new((long)cnt);                                             \
  DUMP(MAPPED_TYPE, RUBY_CONVERT, NATIVE_CONVERT);                                   \
  rb_funcall(output, id_write, 1, str);                                              \
  return Qnil;                                                                       \
}

#define MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, SWAP_COND, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                                                         \
  if (SWAP_COND) {                                                                           \
    if (OBJ_FROZEN(str))                                                                     \
      str = rb_str_dup(str);                                                                 \
    else                                                                                     \
      rb_str_modify(str);                                                                    \
  }                                                                                          \
  char *data = RSTRING_PTR(str);                                                             \
  if (RTEST(length)) {                                                                       \
    res = rb_ary_new_capa(n);                                                                \
    for (long i = 0; i < n; i++) {                                                           \
      MAPPED_TYPE elem;                                                                      \
      memcpy(&elem, data + (size_t)i * sizeof(MAPPED_TYPE), sizeof(MAPPED_TYPE));            \
      rb_ary_store(res, i, RUBY_CONVERT(NATIVE_CONVERT(elem)));                              \
      if (SWAP_COND) {                                                                       \
        elem = MAPPED_SWAP(elem);                                                            \
        memcpy(data + (size_t)i * sizeof(MAPPED_TYPE), &elem, sizeof(MAPPED_TYPE));          \
      }                                                                                      \
    }                                                                                        \
  } else {                                                                                   \
    MAPPED_TYPE elem;                                                                        \
    memcpy(&elem, data, sizeof(MAPPED_TYPE));                                                \
    res = RUBY_CONVERT(NATIVE_CONVERT(elem));                                                \
    if (SWAP_COND) {                                                                         \
      elem = MAPPED_SWAP(elem);                                                              \
      memcpy(data, &elem, sizeof(MAPPED_TYPE));                                              \
    }                                                                                        \
  }                                                                                          \
} while(0)

#define MAKE_CONVERT_ENDIAN(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT)                        \
do {                                                                                                       \
  if (NIL_P(input_big))                                                                                    \
    input_big = rb_funcall(mLibBin, rb_intern("default_big?"), 0);                                         \
  unsigned little_input = RTEST(input_big) ? 0 : 1;                                                        \
  if (NIL_P(output_big))                                                                                   \
    output_big = little_input ? Qtrue : Qfalse;                                                            \
  unsigned little_output = RTEST(output_big) ? 0 : 1;                                                      \
  if (little_input)                                                                                        \
    MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, !little_output, RUBY_CONVERT, NATIVE_CONVERT ## _ ## le ); \
  else                                                                                                     \
    MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, little_output, RUBY_CONVERT, NATIVE_CONVERT ## _ ## be );  \
} while (0)

#define MAKE_CONVERT(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT) \
do {                                                                         \
  (void)input_big;                                                           \
  (void)output_big;                                                          \
  MAKE_CONVERT_LOOP(MAPPED_TYPE, MAPPED_SWAP, 0, RUBY_CONVERT, NATIVE_CONVERT); \
} while (0)


/* convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil) */
#define MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT, CONVERT)          \
static VALUE CLASS ## _convert(int argc, VALUE* argv, VALUE self) {                                        \
  (void)self;                                                                                              \
  VALUE input;                                                                                             \
  VALUE output;                                                                                            \
  VALUE input_big;                                                                                         \
  VALUE output_big;                                                                                        \
  VALUE length;                                                                                            \
  rb_scan_args(argc, argv, "25", &input, &output, &input_big, &output_big, NULL, NULL, &length);           \
  long n = RTEST(length) ? NUM2LONG(length) : 1;                                                           \
  if (n < 0)                                                                                               \
    rb_raise(rb_eArgError, "length must be non-negative: %ld", n);                                         \
  size_t cnt = sizeof(MAPPED_TYPE) * (size_t)n;                                                            \
  VALUE res;                                                                                               \
  VALUE str = rb_funcall(input, id_read, 1, ULL2NUM(cnt));                                                 \
  if (NIL_P(str) || (size_t)RSTRING_LEN(str) < cnt)                                                        \
    rb_raise(rb_eRuntimeError, "could not read enough data: got %ld needed %zu",                           \
        NIL_P(str) ? 0L : RSTRING_LEN(str), cnt);                                                          \
  CONVERT(MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT, NATIVE_CONVERT);                                         \
  rb_funcall(output, id_write, 1, str);                                                                    \
  RB_GC_GUARD(str);                                                                                        \
  return res;                                                                                              \
}

#define MAKE_CLASS_DEFINE(CLASS_NAME, CLASS)                                  \
static void define_ ## CLASS(void) {                                          \
  CLASS = rb_define_class_under(cStructure, #CLASS_NAME, cScalar);            \
  rb_define_singleton_method(CLASS, "align", CLASS ## _align, 0);             \
  rb_define_singleton_method(CLASS, "size", CLASS ## _size, -1);              \
  rb_define_singleton_method(CLASS, "shape", CLASS ## _shape, -1);            \
  rb_define_singleton_method(CLASS, "load", CLASS ## _load, -1);              \
  rb_define_singleton_method(CLASS, "dump", CLASS ## _dump, -1);              \
  rb_define_singleton_method(CLASS, "convert", CLASS ## _convert, -1);        \
}

#define MAKE_STATIC_OBJECT(CLASS) \
static VALUE CLASS;

#define MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_STATIC_OBJECT(CLASS)                                                                                      \
  MAKE_TYPE_ALIGN(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_SIZE(CLASS, MAPPED_TYPE)                                                                             \
  MAKE_TYPE_SHAPE(CLASS, MAPPED_TYPE)                                                                            \
  MAKE_TYPE_LOAD(CLASS, MAPPED_TYPE, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_LOAD ## ENDIAN)                    \
  MAKE_TYPE_DUMP(CLASS, MAPPED_TYPE, RUBY_CONVERT_FROM, NATIVE_CONVERT_FROM, MAKE_DUMP ## ENDIAN)                \
  MAKE_TYPE_CONVERT(CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, NATIVE_CONVERT_TO, MAKE_CONVERT ## ENDIAN) \
  MAKE_CLASS_DEFINE(CLASS_NAME, CLASS)

#define MAKE_CLASS_TYPE_ENDIAN(CLASS_NAME, CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_CLASS_TYPE_ENDIAN_EX(CLASS_NAME, CLASS, MAPPED_TYPE, MAPPED_SWAP, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN)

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
#define MAKE_CONVERT_NAME(NAME, ENDIAN) MAKE_CONVERT_NAME_MAKE_SUFFIX(NAME, ENDIAN, MAKE_ENDIAN_suffix)

#define MAKE_CLASS(CLASS_NAME, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, ENDIAN) \
  MAKE_CLASS_TYPE_ENDIAN(MAKE_CLASS_NAME(CLASS_NAME, ENDIAN),            \
                         MAKE_C_CLASS_NAME(CLASS_NAME, ENDIAN),          \
                         uint ## SIZE ## _t,                             \
                         bswap_uint ## SIZE,                             \
                         RUBY_CONVERT_TO,                                \
                         RUBY_CONVERT_FROM,                              \
                         MAKE_CONVERT_NAME(NATIVE_CONVERT_TO, ENDIAN),   \
                         MAKE_CONVERT_NAME(NATIVE_CONVERT_FROM, ENDIAN), \
                         MAKE_ENDIAN(ENDIAN))

#define MAKE_CLASSES(CLASS_NAME, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM) \
  MAKE_CLASS(CLASS_NAME, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, nil)    \
  MAKE_CLASS(CLASS_NAME, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, little) \
  MAKE_CLASS(CLASS_NAME, SIZE, RUBY_CONVERT_TO, RUBY_CONVERT_FROM, NATIVE_CONVERT_TO, NATIVE_CONVERT_FROM, big)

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


MAKE_CLASSES(Half, 16, DBL2NUM, NUM2DBL, half_to_float, float_to_half)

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

MAKE_CLASSES(PGHalf, 16, DBL2NUM, NUM2DBL, pghalf_to_float, float_to_pghalf)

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

MAKE_CLASSES(Int8, 8, INT2FIX, num2int8, unpack_int8, pack_int8)
MAKE_CLASSES(UInt8, 8, INT2FIX, num2uint8, unpack_uint8, pack_uint8)
MAKE_CLASSES(Int16, 16, INT2FIX, NUM2SHORT, unpack_int16, pack_int16)
MAKE_CLASSES(UInt16, 16, USHORT2NUM, NUM2USHORT, unpack_uint16, pack_uint16)
MAKE_CLASSES(Int32, 32, INT2NUM, NUM2INT, unpack_int32, pack_int32)
MAKE_CLASSES(UInt32, 32, UINT2NUM, NUM2UINT, unpack_uint32, pack_uint32)
MAKE_CLASSES(Int64, 64, LL2NUM, NUM2LL, unpack_int64, pack_int64)
MAKE_CLASSES(UInt64, 64, ULL2NUM, NUM2ULL, unpack_uint64, pack_uint64)
MAKE_CLASSES(Flt, 32, DBL2NUM, NUM2DBL, unpack_float, pack_float)
MAKE_CLASSES(Double, 64, DBL2NUM, NUM2DBL, unpack_double, pack_double)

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
    return rb_funcall(value, rb_intern("bytesize"), 0);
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

static VALUE cStr_load(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE input;
  VALUE length;
  rb_scan_args(argc, argv, "14", &input, NULL, NULL, NULL, &length);
  if (NIL_P(length))
    return rb_funcall(input, rb_intern("readline"), 1, rb_str_new_static("", 1));
  else {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    VALUE str = rb_funcall(input, id_read, 1, length);
    if (NIL_P(str) || RSTRING_LEN(str) < l)
      rb_raise(rb_eRuntimeError,
        "could not read enough data: got %ld needed %zu",
        NIL_P(str) ? 0L : RSTRING_LEN(str), (size_t)l);
    return str;
  }
}

static VALUE cStr_dump(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE value;
  VALUE output;
  VALUE length;
  rb_scan_args(argc, argv, "24", &value, &output, NULL, NULL, NULL, &length);
  Check_Type(value, T_STRING);
  if (NIL_P(length))
    rb_funcall(output, id_write, 1, value);
  else {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    long vl = RSTRING_LEN(value);
    VALUE str;
    if (vl > l)
      str = rb_str_new(RSTRING_PTR(value), l);
    else {
      str = rb_str_buf_new(l);
      rb_str_cat(str, RSTRING_PTR(value), vl);
      rb_str_resize(str, l);
      memset(RSTRING_PTR(str) + vl, 0, (size_t)(l - vl));
    }
    rb_funcall(output, id_write, 1, str);
  }
  return Qnil;
}

static VALUE cStr_convert(int argc, VALUE* argv, VALUE self) {
  (void)self;
  VALUE input;
  VALUE output;
  VALUE length;
  rb_scan_args(argc, argv, "25", &input, &output, NULL, NULL, NULL, NULL, &length);
  VALUE str;
  if (NIL_P(length))
    str = rb_funcall(input, rb_intern("readline"), 1, rb_str_new_static("", 1));
  else {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    str = rb_funcall(input, id_read, 1, length);
    if (NIL_P(str) || RSTRING_LEN(str) < l)
      rb_raise(rb_eRuntimeError,
        "could not read enough data: got %ld needed %zu",
        NIL_P(str) ? 0L : RSTRING_LEN(str), (size_t)l);
  }
  rb_funcall(output, id_write, 1, str);
  return str;
}

static void define_cStr(void) {
  cStr = rb_define_class_under(cStructure, "Str", cScalar);
  /**
   * Returns the alignement of the underlying character type.
   * @return [Integer]
   */
  rb_define_singleton_method(cStr, "align", cStr_align, 0);
  /**
   * @overload size(value, offset = 0, parent = nil, index = nil, length = nil)
   *   Returns the size of a string.
   *   @param value [Object] string to dump.
   *   @param offset [Integer] ignored.
   *   @param parent [Structure] ignored.
   *   @param index [Integer] ignored.
   *   @param length [Integer] if given the length of the vector. Else
   *   the size of the string.
   *   @return [Integer] the size of the string or <tt>sizeof(char) * length</tt>.
   */
  rb_define_singleton_method(cStr, "size", cStr_size, -1);
  /**
   * @overload shape(value, offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
   *   Returns the shape of a string field
   *   @param value [Object] ignored.
   *   @param offset [Integer] start of the shape.
   *   @param parent [Structure] ignored.
   *   @param index [Integer] ignored.
   *   @param kind [Class] shape class. Will be instantiated through
   *     new with the +offset+ and <tt>offset + sizeof($3) * length - 1</tt>.
   *   @param length [Integer] if given the length of the string to
   *     consider. Else the length is the size of the string.
   *   @return [kind] a new instance of +kind+
   */
  rb_define_singleton_method(cStr, "shape", cStr_shape, -1);
  /**
   * @overload load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
   *   Load a string field from +input+, and return it.
   *   @param input [IO] the stream to load the field from.
   *   @param input_big [Boolean] the endianness of +input+
   *   @param parent [Structure] ignored.
   *   @param index [Integer] ignored.
   *   @param length [Integer] if given the length of the string. Else
   *     the string is considered NULL terminated.
   *   @return [String] the Ruby representation of the string.
   */
  rb_define_singleton_method(cStr, "load", cStr_load, -1);
  /**
   * @overload dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
   *   Dump a string field to +output+.
   *   @param value [Numeric, Array<Numeric>] the Ruby representation
   *     of the string.
   *   @param output [IO] the stream to dump the field to.
   *   @param output_big [Boolean] the endianness of +output+.
   *   @param parent [Structure] ignored.
   *   @param index [Integer] ignored.
   *   @param length [Integer] if given the length of the string to dump. Else
   *     the length is the size of the string.
   *   @return [nil]
   */
  rb_define_singleton_method(cStr, "dump", cStr_dump, -1);
  /**
   * @overload convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
   *   Convert a string field by loading it from +input+,
   *   dumping it to +output+, and returning the loaded field.
   *   @param input [IO] the stream to load the field from.
   *   @param output [IO] the stream to dump the field to.
   *   @param input_big [Boolean] the endianness of +input+
   *   @param output_big [Boolean] the endianness of +output+.
   *   @param parent [Structure] ignored.
   *   @param index [Integer] ignored.
   *   @param length [Integer] if given the length of the string to reqd. Else
   *     the string is considered NULL terminated.
   *   @return [String] the Ruby representation of the string.
   */
  rb_define_singleton_method(cStr, "convert", cStr_convert, -1);
}

void define_cScalar(void) {
  id_read = rb_intern("read");
  id_write = rb_intern("write");
  cScalar = rb_define_class_under(cStructure, "Scalar", rb_cObject);
  /**
   * Returns false as scalars are not required to be aligned.
   * @return [false] return false.
   */
  rb_define_singleton_method(cScalar, "always_align", cScalar_always_align, 0);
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
}


