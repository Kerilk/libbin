#include "ruby.h"
#include "./libbin_c.h"

VALUE cField;
VALUE mLibBin;
VALUE cStructure;
VALUE eLibBinError;
VALUE eLibBinEOFError;
VALUE eLibBinValidationError;
VALUE eLibBinAlignmentError;
static VALUE cStructure_sclass;

static VALUE rb_re_dot_dot;
static VALUE rb_str___parent;
static VALUE rb_str_backslash;
static VALUE rb_str_dot;

static ID id_ivar_structure;
static ID id_ivar_field;
static ID id_ivar_offset;
static ID id_ivar_index;
static ID id_initialize, id_instance_method, id_method, id_owner, id_source_location;
static ID id_Enum, id_Bitfield;
static ID id_decode, id_encode;
static ID id___set_value, id___get_value;
static ID id_ivar_type, id_ivar_map_to, id_ivar_map_from;
static ID id_ivar_compiled_fast, id_ivar_custom_initialize;

enum libbin_leaf_kind {
  LEAF_NONE = 0,
  LEAF_SCALAR = 1,
  LEAF_ENUM = 2,
  LEAF_BITFIELD = 3
};

#ifdef HAVE_RB_RACTOR_LOCAL_STORAGE_VALUE_NEWKEY
static rb_ractor_local_key_t libbin_ractor_flags_key;
#endif

struct cField_data {
  VALUE name;
  VALUE type;
  VALUE length;
  VALUE count;
  VALUE offset;
  VALUE sequence;
  VALUE condition;
  VALUE relative_offset;
  VALUE align;
  VALUE expect;
  VALUE null_offset;
  VALUE byte_size;
  /* non-VALUE fields below; cField_mark / cField_compact cover all VALUEs above */
  ID getter;
  ID setter;
  ID ivar;
  uint8_t scalar_kind;
  uint8_t is_static_simple;
  uint8_t type_is_struct;
  uint8_t count_uses_bulk;
  uint8_t leaf_kind;
  uint8_t leaf_scalar_kind;
  uint8_t bf_use_alloc;
};

static void cField_mark(void* data) {
  struct cField_data *d = (struct cField_data *)data;
  LIBBIN_GC_MARK(d->name);
  LIBBIN_GC_MARK(d->type);
  LIBBIN_GC_MARK(d->length);
  LIBBIN_GC_MARK(d->count);
  LIBBIN_GC_MARK(d->offset);
  LIBBIN_GC_MARK(d->sequence);
  LIBBIN_GC_MARK(d->condition);
  LIBBIN_GC_MARK(d->relative_offset);
  LIBBIN_GC_MARK(d->align);
  LIBBIN_GC_MARK(d->expect);
  LIBBIN_GC_MARK(d->null_offset);
  LIBBIN_GC_MARK(d->byte_size);
}

#ifdef HAVE_RB_GC_LOCATION
static void cField_compact(void* data) {
  struct cField_data *d = (struct cField_data *)data;
  d->name = rb_gc_location(d->name);
  d->type = rb_gc_location(d->type);
  d->length = rb_gc_location(d->length);
  d->count = rb_gc_location(d->count);
  d->offset = rb_gc_location(d->offset);
  d->sequence = rb_gc_location(d->sequence);
  d->condition = rb_gc_location(d->condition);
  d->relative_offset = rb_gc_location(d->relative_offset);
  d->align = rb_gc_location(d->align);
  d->expect = rb_gc_location(d->expect);
  d->null_offset = rb_gc_location(d->null_offset);
  d->byte_size = rb_gc_location(d->byte_size);
}
#endif

static size_t cField_size(const void* data) {
  (void)data;
  return sizeof(struct cField_data);
}

static const rb_data_type_t cField_type = {
  .wrap_struct_name = "cField_data",
  .function = {
    .dmark = cField_mark,
    .dfree = RUBY_DEFAULT_FREE,
    .dsize = cField_size,
#ifdef HAVE_RB_GC_LOCATION
    .dcompact = cField_compact,
#endif
  },
  .data = NULL,
  .flags = RUBY_TYPED_FREE_IMMEDIATELY
#ifdef RUBY_TYPED_FROZEN_SHAREABLE
         | RUBY_TYPED_FROZEN_SHAREABLE
#endif
};

static VALUE cField_alloc(VALUE self) {
  struct cField_data *data;
  VALUE res = TypedData_Make_Struct(self, struct cField_data, &cField_type, data);
  return res;
}

static ID id_gsub;
static ID id_eval;
static VALUE rb_field_eval_binding;

#ifdef HAVE_RB_RACTOR_MAKE_SHAREABLE
static VALUE cField_protect_make_shareable(VALUE obj) {
  return rb_ractor_make_shareable(obj);
}
#endif

static inline VALUE cField_preprocess_expression(VALUE expression) {
  if (SYMBOL_P(expression) && expression != sym_eof)
    expression = rb_sym2str(expression);
  if (T_STRING == TYPE(expression)) {
    VALUE proc = rb_str_new_cstr("proc {");
    rb_str_buf_append(proc, rb_funcall(rb_funcall(expression, id_gsub, 2, rb_re_dot_dot, rb_str___parent), id_gsub, 2, rb_str_backslash, rb_str_dot));
    rb_str_cat_cstr(proc, "}");
    VALUE res = rb_funcall(rb_mKernel, id_eval, 2, proc, rb_field_eval_binding);
#ifdef HAVE_RB_RACTOR_MAKE_SHAREABLE
    int state = 0;
    rb_protect(cField_protect_make_shareable, res, &state);
    if (state)
      rb_set_errinfo(Qnil);
#endif
    return res;
  } else
    return expression;
}

static VALUE cField_initialize(
    VALUE self,
    VALUE name,
    VALUE type,
    VALUE length,
    VALUE count,
    VALUE offset,
    VALUE sequence,
    VALUE condition,
    VALUE relative_offset,
    VALUE align,
    VALUE expect,
    VALUE null_offset,
    VALUE byte_size) {
  struct cField_data *data;
  TypedData_Get_Struct(self, struct cField_data, &cField_type, data);
  if (RTEST(align)) {
    long long a = NUM2LL(align);
    if (a <= 0 || (a & (a - 1)))
      rb_raise(eLibBinAlignmentError, "alignment is not a power of 2: %lld", a);
  }
  if (RTEST(null_offset))
    (void)NUM2LL(null_offset);
  data->name = name;
  if (NIL_P(name)) {
    data->getter = 0;
    data->setter = 0;
    data->ivar = 0;
  } else {
    VALUE tmp = rb_str_dup(rb_obj_as_string(name));
    data->getter = rb_intern_str(tmp);
    VALUE ivar_str = rb_str_new_cstr("@");
    rb_str_buf_append(ivar_str, tmp);
    data->ivar = rb_intern_str(ivar_str);
    data->setter = rb_intern_str(rb_str_cat(tmp, "=", 1));
  }
  data->type = cField_preprocess_expression(type);
  data->length = cField_preprocess_expression(length);
  data->count = cField_preprocess_expression(count);
  data->offset = cField_preprocess_expression(offset);
  data->sequence = sequence;
  data->condition = cField_preprocess_expression(condition);
  data->relative_offset = relative_offset;
  data->align = align;
  data->expect = expect;
  data->null_offset = null_offset;
  data->byte_size = cField_preprocess_expression(byte_size);
  data->scalar_kind = (uint8_t)libbin_lookup_scalar_kind(data->type);
  data->type_is_struct = (RB_TYPE_P(data->type, T_CLASS) && RTEST(rb_class_inherited_p(data->type, cStructure))) ? 1 : 0;
  data->leaf_kind = LEAF_NONE;
  data->leaf_scalar_kind = SCALAR_NONE;
  data->bf_use_alloc = 0;
  if (data->scalar_kind != SCALAR_NONE) {
    data->leaf_kind = LEAF_SCALAR;
  } else if (RB_TYPE_P(data->type, T_CLASS)) {
    if (rb_const_defined(mLibBin, id_Enum)) {
      VALUE cEnum = rb_const_get(mLibBin, id_Enum);
      if (data->type != cEnum && RTEST(rb_class_inherited_p(data->type, cEnum))) {
        VALUE utype = rb_attr_get(data->type, id_ivar_type);
        libbin_scalar_kind_t lsk = libbin_lookup_scalar_kind(utype);
        if (lsk >= SCALAR_INT8 && lsk <= SCALAR_UINT64_BE) {
          data->leaf_kind = LEAF_ENUM;
          data->leaf_scalar_kind = (uint8_t)lsk;
        }
      }
    }
    if (data->leaf_kind == LEAF_NONE && rb_const_defined(mLibBin, id_Bitfield)) {
      VALUE cBitfield = rb_const_get(mLibBin, id_Bitfield);
      if (data->type != cBitfield && RTEST(rb_class_inherited_p(data->type, cBitfield))) {
        VALUE utype = rb_attr_get(data->type, id_ivar_type);
        libbin_scalar_kind_t lsk = libbin_lookup_scalar_kind(utype);
        if (lsk >= SCALAR_INT8 && lsk <= SCALAR_UINT64_BE) {
          data->leaf_kind = LEAF_BITFIELD;
          data->leaf_scalar_kind = (uint8_t)lsk;
          VALUE um = rb_funcall(data->type, id_instance_method, 1, ID2SYM(id_initialize));
          VALUE init_owner = rb_funcall(um, id_owner, 0);
          if (init_owner == cBitfield ||
              (RTEST(rb_attr_get(data->type, id_ivar_compiled_fast)) &&
               !RTEST(rb_attr_get(data->type, id_ivar_custom_initialize)) &&
               init_owner == data->type)) {
            data->bf_use_alloc = 1;
          }
        }
      }
    }
  }
  data->is_static_simple = (
    !RTEST(data->sequence) &&
    !RTEST(data->condition) &&
    !RTEST(data->offset) &&
    !RTEST(data->align) &&
    !RTEST(data->count) &&
    NIL_P(data->expect) &&
    NIL_P(data->byte_size) &&
    data->length != sym_eof &&
    !rb_obj_is_proc(data->type) &&
    !rb_obj_is_proc(data->length)
  ) ? 1 : 0;
  int is_array_len_type =
    (data->scalar_kind >= SCALAR_HALF && data->scalar_kind <= SCALAR_DOUBLE_BE) ||
    data->leaf_kind == LEAF_ENUM ||
    data->leaf_kind == LEAF_BITFIELD ||
    data->type_is_struct;
  size_t elem_bytes = data->scalar_kind != SCALAR_NONE
    ? libbin_scalar_elem_size((libbin_scalar_kind_t)data->scalar_kind)
    : (data->leaf_scalar_kind != SCALAR_NONE ? libbin_scalar_elem_size((libbin_scalar_kind_t)data->leaf_scalar_kind) : 0);
  int align_ok = !RTEST(data->align) || (elem_bytes > 0 && (elem_bytes % (size_t)NUM2LL(data->align) == 0));
  data->count_uses_bulk = (
    RTEST(data->count) &&
    NIL_P(data->length) &&
    !RTEST(data->sequence) &&
    !RTEST(data->condition) &&
    !RTEST(data->offset) &&
    NIL_P(data->expect) &&
    NIL_P(data->byte_size) &&
    !rb_obj_is_proc(data->type) &&
    is_array_len_type &&
    align_ok
  ) ? 1 : 0;
#if defined(HAVE_RB_RACTOR_SHAREABLE_P) && defined(HAVE_RB_RACTOR_MAKE_SHAREABLE)
  if (rb_ractor_shareable_p(data->name) &&
      rb_ractor_shareable_p(data->type) &&
      rb_ractor_shareable_p(data->length) &&
      rb_ractor_shareable_p(data->count) &&
      rb_ractor_shareable_p(data->offset) &&
      rb_ractor_shareable_p(data->sequence) &&
      rb_ractor_shareable_p(data->condition) &&
      rb_ractor_shareable_p(data->relative_offset) &&
      rb_ractor_shareable_p(data->align) &&
      rb_ractor_shareable_p(data->expect) &&
      rb_ractor_shareable_p(data->null_offset) &&
      rb_ractor_shareable_p(data->byte_size)) {
    rb_ractor_make_shareable(self);
  }
#endif
  return self;
}

#define FIELD_STATE_GETTER(propname) cField_get_ ## propname

#define CREATE_FIELD_STATE_GETTER(propname)                           \
static VALUE FIELD_STATE_GETTER(propname) (VALUE self) {              \
  struct cField_data *data;                                           \
  TypedData_Get_Struct(self, struct cField_data, &cField_type, data); \
  return data->propname ;                                             \
}

#define DEFINE_FIELD_STATE_GETTER(propname) \
  rb_define_method(cField, #propname, FIELD_STATE_GETTER(propname), 0)

#define DEFINE_FIELD_STATE_GETTER_BOOL(propname) \
  rb_define_method(cField, #propname "?", FIELD_STATE_GETTER(propname), 0)

CREATE_FIELD_STATE_GETTER(name)
CREATE_FIELD_STATE_GETTER(type)
CREATE_FIELD_STATE_GETTER(length)
CREATE_FIELD_STATE_GETTER(count)
CREATE_FIELD_STATE_GETTER(offset)
CREATE_FIELD_STATE_GETTER(sequence)
CREATE_FIELD_STATE_GETTER(condition)
CREATE_FIELD_STATE_GETTER(relative_offset)
CREATE_FIELD_STATE_GETTER(align)
CREATE_FIELD_STATE_GETTER(expect)
CREATE_FIELD_STATE_GETTER(null_offset)
CREATE_FIELD_STATE_GETTER(byte_size)

static void cStructure_mark(void* data) {
  if (!data)
    return;
  struct cStructure_state *d = (struct cStructure_state *)data;
  LIBBIN_GC_MARK(d->__input);
  LIBBIN_GC_MARK(d->__output);
  LIBBIN_GC_MARK(d->__input_big);
  LIBBIN_GC_MARK(d->__output_big);
  LIBBIN_GC_MARK(d->__parent);
  LIBBIN_GC_MARK(d->__index);
  LIBBIN_GC_MARK(d->__position);
  LIBBIN_GC_MARK(d->__cur_position);
  LIBBIN_GC_MARK(d->__offset);
  LIBBIN_GC_MARK(d->__condition);
  LIBBIN_GC_MARK(d->__type);
  LIBBIN_GC_MARK(d->__length);
  LIBBIN_GC_MARK(d->__count);
  LIBBIN_GC_MARK(d->__iterator);
  LIBBIN_GC_MARK(d->__value);
}

#ifdef HAVE_RB_GC_LOCATION
static void cStructure_compact(void* data) {
  if (!data)
    return;
  struct cStructure_state *d = (struct cStructure_state *)data;
  d->__input = rb_gc_location(d->__input);
  d->__output = rb_gc_location(d->__output);
  d->__input_big = rb_gc_location(d->__input_big);
  d->__output_big = rb_gc_location(d->__output_big);
  d->__parent = rb_gc_location(d->__parent);
  d->__index = rb_gc_location(d->__index);
  d->__position = rb_gc_location(d->__position);
  d->__cur_position = rb_gc_location(d->__cur_position);
  d->__offset = rb_gc_location(d->__offset);
  d->__condition = rb_gc_location(d->__condition);
  d->__type = rb_gc_location(d->__type);
  d->__length = rb_gc_location(d->__length);
  d->__count = rb_gc_location(d->__count);
  d->__iterator = rb_gc_location(d->__iterator);
  d->__value = rb_gc_location(d->__value);
}
#endif

static void cStructure_free(void* data) {
  if (data && ((struct cStructure_state *)data)->on_heap)
    xfree(data);
}

static size_t cStructure_size(const void* data) {
  return data ? sizeof(struct cStructure_state) : 0;
}

static const rb_data_type_t cStructure_type = {
  .wrap_struct_name = "cStructure_state",
  .function = {
    .dmark = cStructure_mark,
    .dfree = cStructure_free,
    .dsize = cStructure_size,
#ifdef HAVE_RB_GC_LOCATION
    .dcompact = cStructure_compact,
#endif
  },
  .data = NULL,
  .flags = RUBY_TYPED_FREE_IMMEDIATELY
};

static inline void cStructure_init_state(struct cStructure_state *data, uint8_t on_heap) {
  data->__input = Qnil;
  data->__output = Qnil;
  data->__input_big = Qnil;
  data->__output_big = Qnil;
  data->__parent = Qnil;
  data->__index = Qnil;
  data->__position = Qnil;
  data->__cur_position = Qnil;
  data->__offset = Qnil;
  data->__condition = Qnil;
  data->__type = Qnil;
  data->__length = Qnil;
  data->__count = Qnil;
  data->__iterator = Qnil;
  data->__value = Qnil;
  data->active_ctx = NULL;
  data->on_heap = on_heap;
}

static inline struct cStructure_state *cStructure_state_ptr(VALUE self) {
  struct cStructure_state *data;
  TypedData_Get_Struct(self, struct cStructure_state, &cStructure_type, data);
  return data;
}

static struct cStructure_state *cStructure_ensure_heap_state(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (data)
    return data;
  data = ALLOC(struct cStructure_state);
  cStructure_init_state(data, 1);
  RTYPEDDATA_DATA(self) = data;
  return data;
}

static VALUE cStructure_alloc(VALUE self) {
  return TypedData_Wrap_Struct(self, &cStructure_type, NULL);
}

static VALUE cStructure_initialize(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (data)
    cStructure_init_state(data, data->on_heap);
  return self;
}

#define STRUCT_STATE_GETTER(propname) cStructure_get_ ## propname
#define STRUCT_STATE_SETTER(propname) cStructure_set_ ## propname

#define CREATE_STRUCT_STATE_ACCESSORS(propname)                               \
static VALUE STRUCT_STATE_GETTER(propname) (VALUE self) {                     \
  struct cStructure_state *data = cStructure_state_ptr(self);                 \
  return data ? data->__ ## propname : Qnil;                                  \
}                                                                             \
static VALUE STRUCT_STATE_SETTER(propname) (VALUE self, VALUE propname) {     \
  struct cStructure_state *data = cStructure_ensure_heap_state(self);         \
  return data->__ ## propname = propname;                                     \
}

#define DEFINE_STRUCT_STATE_ACCESSORS(propname)                                       \
do {                                                                                  \
  rb_define_method(cStructure, "__" #propname, STRUCT_STATE_GETTER(propname), 0);     \
  rb_define_method(cStructure, "__" #propname "=", STRUCT_STATE_SETTER(propname), 1); \
} while(0)

CREATE_STRUCT_STATE_ACCESSORS(parent)
CREATE_STRUCT_STATE_ACCESSORS(index)
CREATE_STRUCT_STATE_ACCESSORS(position)
CREATE_STRUCT_STATE_ACCESSORS(cur_position)
CREATE_STRUCT_STATE_ACCESSORS(input)
CREATE_STRUCT_STATE_ACCESSORS(output)

CREATE_STRUCT_STATE_ACCESSORS(offset)
CREATE_STRUCT_STATE_ACCESSORS(condition)
CREATE_STRUCT_STATE_ACCESSORS(type)
CREATE_STRUCT_STATE_ACCESSORS(length)
CREATE_STRUCT_STATE_ACCESSORS(count)
CREATE_STRUCT_STATE_ACCESSORS(iterator)
CREATE_STRUCT_STATE_ACCESSORS(value)

/* Cached IDs */
static ID id_instance_exec;
static ID id_fields;
static ID id_last, id_values, id_compact, id_output, id_print;
static ID id_unpack, id_pack, id_first;
static ID id___libbin_flags, id___libbin_flags_gen;
static ID id_stride, id___extend_range, id___endian;

static ID id___set_load_state, id___unset_load_state;
static ID id___load_field, id___load_fields, id_load, id___load;
static ID id___set_dump_state, id___unset_dump_state;
static ID id___dump_field, id___dump_fields, id_dump, id___dump;
static ID id___set_convert_state, id___unset_convert_state;
static ID id___convert_field, id___convert_fields, id_convert, id___convert;
static ID id___set_size_state, id___unset_size_state;
static ID id___shape_field, id___shape_fields, id_shape, id___shape;

static inline VALUE libbin_resolve_big(VALUE klass, VALUE explicit_endian) {
  if (explicit_endian == sym_little)
    return Qfalse;
  if (explicit_endian == sym_big)
    return Qtrue;
  if (!NIL_P(explicit_endian) && explicit_endian != Qundef)
    rb_raise(rb_eArgError, "endian must be :little, :big, or nil (got %+" PRIsVALUE ")", explicit_endian);
  VALUE cls_big = rb_attr_get(klass, id___endian);
  if (!NIL_P(cls_big))
    return cls_big;
  return libbin_default_big() ? Qtrue : Qfalse;
}

static inline VALUE libbin_big_to_endian_sym(VALUE big_val) {
  if (NIL_P(big_val))
    return Qnil;
  return RTEST(big_val) ? sym_big : sym_little;
}

static inline VALUE libbin_endian_sym_to_big_or_nil(VALUE val) {
  if (NIL_P(val))
    return Qnil;
  if (val == sym_little)
    return Qfalse;
  if (val == sym_big)
    return Qtrue;
  rb_raise(rb_eArgError, "endian must be :little, :big, or nil (got %+" PRIsVALUE ")", val);
}

static VALUE cStructure_get_input_endian(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return data ? libbin_big_to_endian_sym(data->__input_big) : Qnil;
}

static VALUE cStructure_set_input_endian(VALUE self, VALUE val) {
  VALUE big = libbin_endian_sym_to_big_or_nil(val);
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__input_big = big;
  return val;
}

static VALUE cStructure_get_output_endian(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return data ? libbin_big_to_endian_sym(data->__output_big) : Qnil;
}

static VALUE cStructure_set_output_endian(VALUE self, VALUE val) {
  VALUE big = libbin_endian_sym_to_big_or_nil(val);
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__output_big = big;
  return val;
}

/* Override detection bitmask for Structure subclasses */
#define LIBBIN_OVR_INIT           (1u << 0)
#define LIBBIN_OVR_INST_LOAD      (1u << 1)
#define LIBBIN_OVR_SINGL_LOAD     (1u << 2)
#define LIBBIN_OVR_INST_DUMP      (1u << 3)
#define LIBBIN_OVR_SINGL_DUMP     (1u << 4)
#define LIBBIN_OVR_INST_CONVERT   (1u << 5)
#define LIBBIN_OVR_SINGL_CONVERT  (1u << 6)
#define LIBBIN_OVR_LOAD_FIELDS    (1u << 7)
#define LIBBIN_OVR_DUMP_FIELDS    (1u << 8)
#define LIBBIN_OVR_CONVERT_FIELDS (1u << 9)
#define LIBBIN_OVR_LOAD_FIELD     (1u << 10)
#define LIBBIN_OVR_DUMP_FIELD     (1u << 11)
#define LIBBIN_OVR_CONVERT_FIELD  (1u << 12)
#define LIBBIN_OVR_SET_LOAD       (1u << 13)
#define LIBBIN_OVR_SET_DUMP       (1u << 14)
#define LIBBIN_OVR_SET_CONVERT    (1u << 15)
#define LIBBIN_OVR_ACCESSORS      (1u << 16)
#define LIBBIN_ALL_SCALAR_LEAF    (1u << 17)
#define LIBBIN_HAS_STRIDE         (1u << 18)
#define LIBBIN_HAS_OFFSET_FIELD   (1u << 19)
#define LIBBIN_LEAF_TYPES_VALID   (1u << 20)

#define LIBBIN_FAST_LOAD_MASK \
  (LIBBIN_OVR_INST_LOAD | LIBBIN_OVR_SET_LOAD | LIBBIN_OVR_LOAD_FIELDS | LIBBIN_OVR_LOAD_FIELD)
#define LIBBIN_FAST_DUMP_MASK \
  (LIBBIN_OVR_INST_DUMP | LIBBIN_OVR_SET_DUMP | LIBBIN_OVR_DUMP_FIELDS | LIBBIN_OVR_DUMP_FIELD)
#define LIBBIN_FAST_CONVERT_MASK \
  (LIBBIN_OVR_INST_CONVERT | LIBBIN_OVR_SET_CONVERT | LIBBIN_OVR_CONVERT_FIELDS | LIBBIN_OVR_CONVERT_FIELD)

static uint64_t libbin_override_gen = 1;
static VALUE rb_data_types_file = Qnil;

static VALUE cStructure_method_added(VALUE self, VALUE mid) {
  (void)self;
  (void)mid;
  LIBBIN_ATOMIC_INC(&libbin_override_gen);
  return Qnil;
}

static VALUE cStructure_singleton_method_added(VALUE self, VALUE mid) {
  (void)self;
  (void)mid;
  LIBBIN_ATOMIC_INC(&libbin_override_gen);
  return Qnil;
}

static VALUE cStructure_bump_override_gen(VALUE self) {
  (void)self;
  LIBBIN_ATOMIC_INC(&libbin_override_gen);
  return Qnil;
}

static VALUE cStructure_preprocess_expression(VALUE self, VALUE expr) {
  (void)self;
  return cField_preprocess_expression(expr);
}

static VALUE cStructure_set_data_types_file(VALUE self, VALUE path) {
  (void)self;
  Check_Type(path, T_STRING);
  rb_data_types_file = rb_obj_freeze(rb_str_dup(path));
#ifdef HAVE_RB_RACTOR_MAKE_SHAREABLE
  rb_ractor_make_shareable(rb_data_types_file);
#endif
  rb_gc_register_mark_object(rb_data_types_file);
  LIBBIN_ATOMIC_INC(&libbin_override_gen);
  return Qnil;
}

static inline int is_default_accessor_method(VALUE klass, ID mid) {
  VALUE um = rb_funcall(klass, id_instance_method, 1, ID2SYM(mid));
  if (!RTEST(rb_class_inherited_p(rb_funcall(um, id_owner, 0), cStructure)))
    return 0;
  VALUE sl = rb_funcall(um, id_source_location, 0);
  if (!RB_TYPE_P(sl, T_ARRAY) || RARRAY_LEN(sl) < 1)
    return 0;
  if (NIL_P(rb_data_types_file))
    return 0;
  return RTEST(rb_str_equal(rb_ary_entry(sl, 0), rb_data_types_file));
}

static inline int method_owned_by(VALUE klass, ID mid, VALUE expected_owner) {
  VALUE um = rb_funcall(klass, id_instance_method, 1, ID2SYM(mid));
  return rb_funcall(um, id_owner, 0) == expected_owner;
}

static inline int singl_method_owned_by(VALUE klass, ID mid, VALUE expected_owner) {
  VALUE m = rb_funcall(klass, id_method, 1, ID2SYM(mid));
  return rb_funcall(m, id_owner, 0) == expected_owner;
}

static uint32_t libbin_compute_structure_flags(VALUE klass) {
  uint32_t flags = 0;
  if (!method_owned_by(klass, id_initialize, cStructure))
    flags |= LIBBIN_OVR_INIT;
  if (!method_owned_by(klass, id___load, cStructure))
    flags |= LIBBIN_OVR_INST_LOAD;
  if (!singl_method_owned_by(klass, id_load, cStructure_sclass))
    flags |= LIBBIN_OVR_SINGL_LOAD;
  if (!method_owned_by(klass, id___dump, cStructure))
    flags |= LIBBIN_OVR_INST_DUMP;
  if (!singl_method_owned_by(klass, id_dump, cStructure_sclass))
    flags |= LIBBIN_OVR_SINGL_DUMP;
  if (!method_owned_by(klass, id___convert, cStructure))
    flags |= LIBBIN_OVR_INST_CONVERT;
  if (!singl_method_owned_by(klass, id_convert, cStructure_sclass))
    flags |= LIBBIN_OVR_SINGL_CONVERT;
  if (!method_owned_by(klass, id___load_fields, cStructure))
    flags |= LIBBIN_OVR_LOAD_FIELDS;
  if (!method_owned_by(klass, id___dump_fields, cStructure))
    flags |= LIBBIN_OVR_DUMP_FIELDS;
  if (!method_owned_by(klass, id___convert_fields, cStructure))
    flags |= LIBBIN_OVR_CONVERT_FIELDS;
  if (!method_owned_by(klass, id___load_field, cStructure))
    flags |= LIBBIN_OVR_LOAD_FIELD;
  if (!method_owned_by(klass, id___dump_field, cStructure))
    flags |= LIBBIN_OVR_DUMP_FIELD;
  if (!method_owned_by(klass, id___convert_field, cStructure))
    flags |= LIBBIN_OVR_CONVERT_FIELD;
  if (!method_owned_by(klass, id___set_load_state, cStructure) ||
      !method_owned_by(klass, id___unset_load_state, cStructure))
    flags |= LIBBIN_OVR_SET_LOAD;
  if (!method_owned_by(klass, id___set_dump_state, cStructure) ||
      !method_owned_by(klass, id___unset_dump_state, cStructure))
    flags |= LIBBIN_OVR_SET_DUMP;
  if (!method_owned_by(klass, id___set_convert_state, cStructure) ||
      !method_owned_by(klass, id___unset_convert_state, cStructure))
    flags |= LIBBIN_OVR_SET_CONVERT;

  VALUE stride = rb_attr_get(klass, id_stride);
  int has_stride = RTEST(stride);
  if (has_stride)
    flags |= LIBBIN_HAS_STRIDE;

  VALUE cEnum = rb_const_defined(mLibBin, id_Enum) ? rb_const_get(mLibBin, id_Enum) : Qnil;
  VALUE cEnum_sclass = NIL_P(cEnum) ? Qnil : rb_singleton_class(cEnum);
  VALUE cBitfield = rb_const_defined(mLibBin, id_Bitfield) ? rb_const_get(mLibBin, id_Bitfield) : Qnil;
  VALUE cBitfield_sclass = NIL_P(cBitfield) ? Qnil : rb_singleton_class(cBitfield);

  VALUE fields = rb_attr_get(klass, id_fields);
  if (!RB_TYPE_P(fields, T_ARRAY)) {
    flags |= LIBBIN_OVR_ACCESSORS;
  } else {
    int all_scalar_leaf = !has_stride;
    int leaf_types_valid = 1;
    for (long i = 0; i < RARRAY_LEN(fields); i++) {
      VALUE field = rb_ary_entry(fields, i);
      struct cField_data *fd;
      TypedData_Get_Struct(field, struct cField_data, &cField_type, fd);
      if (RTEST(fd->offset))
        flags |= LIBBIN_HAS_OFFSET_FIELD;
      int field_is_leaf = 0;
      if (fd->leaf_kind == LEAF_SCALAR) {
        field_is_leaf = 1;
      } else if (fd->leaf_kind == LEAF_ENUM && !NIL_P(cEnum)) {
        VALUE cur_type = rb_attr_get(fd->type, id_ivar_type);
        VALUE map_to = rb_attr_get(fd->type, id_ivar_map_to);
        VALUE map_from = rb_attr_get(fd->type, id_ivar_map_from);
        if (libbin_lookup_scalar_kind(cur_type) == fd->leaf_scalar_kind &&
            RB_TYPE_P(map_to, T_HASH) && RB_TYPE_P(map_from, T_HASH) &&
            singl_method_owned_by(fd->type, id_load, cEnum_sclass) &&
            singl_method_owned_by(fd->type, id_dump, cEnum_sclass) &&
            singl_method_owned_by(fd->type, id_convert, cEnum_sclass) &&
            singl_method_owned_by(fd->type, id_decode, cEnum_sclass) &&
            singl_method_owned_by(fd->type, id_encode, cEnum_sclass)) {
          field_is_leaf = 1;
        } else {
          leaf_types_valid = 0;
        }
      } else if (fd->leaf_kind == LEAF_BITFIELD && !NIL_P(cBitfield)) {
        VALUE cur_type = rb_attr_get(fd->type, id_ivar_type);
        int init_ok = !fd->bf_use_alloc ||
          method_owned_by(fd->type, id_initialize, cBitfield) ||
          (RTEST(rb_attr_get(fd->type, id_ivar_compiled_fast)) &&
           !RTEST(rb_attr_get(fd->type, id_ivar_custom_initialize)) &&
           method_owned_by(fd->type, id_initialize, fd->type));
        if (libbin_lookup_scalar_kind(cur_type) == fd->leaf_scalar_kind &&
            init_ok &&
            singl_method_owned_by(fd->type, id_load, cBitfield_sclass) &&
            singl_method_owned_by(fd->type, id_dump, cBitfield_sclass) &&
            singl_method_owned_by(fd->type, id_convert, cBitfield_sclass)) {
          field_is_leaf = 1;
        } else {
          leaf_types_valid = 0;
        }
      }
      if (!fd->is_static_simple || !field_is_leaf)
        all_scalar_leaf = 0;
      if (!NIL_P(fd->name)) {
        if (!is_default_accessor_method(klass, fd->getter) ||
            !is_default_accessor_method(klass, fd->setter)) {
          flags |= LIBBIN_OVR_ACCESSORS;
        }
      }
    }
    if (leaf_types_valid)
      flags |= LIBBIN_LEAF_TYPES_VALID;
    if (all_scalar_leaf && !(flags & LIBBIN_OVR_ACCESSORS))
      flags |= LIBBIN_ALL_SCALAR_LEAF;
  }
  return flags;
}

struct libbin_set_flags_args {
  VALUE klass;
  uint32_t flags;
  uint64_t gen;
};

static VALUE libbin_set_class_flags_cb(VALUE arg) {
  struct libbin_set_flags_args *a = (struct libbin_set_flags_args *)arg;
  rb_ivar_set(a->klass, id___libbin_flags, ULONG2NUM(a->flags));
  rb_ivar_set(a->klass, id___libbin_flags_gen, ULL2NUM(a->gen));
  return Qnil;
}

static inline uint32_t libbin_get_structure_flags(VALUE klass) {
  uint64_t cur_gen = LIBBIN_ATOMIC_LOAD(&libbin_override_gen);
  VALUE gen = rb_attr_get(klass, id___libbin_flags_gen);
  if (!NIL_P(gen) && NUM2ULL(gen) == cur_gen) {
    return (uint32_t)NUM2ULONG(rb_attr_get(klass, id___libbin_flags));
  }
#ifdef HAVE_RB_RACTOR_LOCAL_STORAGE_VALUE_NEWKEY
  VALUE rhash = rb_ractor_local_storage_value(libbin_ractor_flags_key);
  if (RB_TYPE_P(rhash, T_HASH)) {
    VALUE entry = rb_hash_lookup(rhash, klass);
    if (RB_TYPE_P(entry, T_ARRAY) && RARRAY_LEN(entry) == 2 &&
        NUM2ULL(rb_ary_entry(entry, 0)) == cur_gen) {
      return (uint32_t)NUM2ULONG(rb_ary_entry(entry, 1));
    }
  }
#endif
  uint32_t flags = libbin_compute_structure_flags(klass);
  struct libbin_set_flags_args args = { klass, flags, cur_gen };
  int state = 0;
  rb_protect(libbin_set_class_flags_cb, (VALUE)&args, &state);
  if (state) {
    VALUE err = rb_errinfo();
    if (rb_obj_is_kind_of(err, rb_eStandardError)) {
      rb_set_errinfo(Qnil);
#ifdef HAVE_RB_RACTOR_LOCAL_STORAGE_VALUE_NEWKEY
      if (!RB_TYPE_P(rhash, T_HASH)) {
        rhash = rb_hash_new();
        rb_ractor_local_storage_value_set(libbin_ractor_flags_key, rhash);
      }
      rb_hash_aset(rhash, klass, rb_ary_new_from_args(2, ULL2NUM(cur_gen), ULONG2NUM(flags)));
#endif
    } else {
      rb_jump_tag(state);
    }
  }
  return flags;
}

void libbin_ctx_sync_to_ruby(libbin_ctx_t *ctx) {
  if (!ctx)
    return;
  if (ctx->has_in)
    libbin_io_sync_to_ruby(&ctx->in_io);
  if (ctx->has_out)
    libbin_io_sync_to_ruby(&ctx->out_io);
}

void libbin_ctx_sync_from_ruby(libbin_ctx_t *ctx) {
  if (!ctx)
    return;
  if (ctx->has_in)
    libbin_io_sync_from_ruby(&ctx->in_io);
  if (ctx->has_out)
    libbin_io_sync_from_ruby(&ctx->out_io);
}

libbin_ctx_t *libbin_ctx_from_parent(VALUE parent, VALUE input, VALUE output, uint8_t mode) {
  if (!RTEST(parent) || !rb_obj_is_kind_of(parent, cStructure))
    return NULL;
  struct cStructure_state *pdata = cStructure_state_ptr(parent);
  if (!pdata)
    return NULL;
  libbin_ctx_t *ctx = pdata->active_ctx;
  if (!ctx)
    return NULL;
  if (mode == 0 && (!ctx->has_in || ctx->in_io.io != input))
    return NULL;
  if (mode == 1 && (!ctx->has_out || ctx->out_io.io != output))
    return NULL;
  if (mode == 2 && (!ctx->has_in || !ctx->has_out || ctx->in_io.io != input || ctx->out_io.io != output))
    return NULL;
  return ctx;
}

static inline VALUE cStructure_restore_context(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (!data)
    return Qnil;
  data->__iterator = Qnil;
  data->__type = Qnil;
  data->__length = Qnil;
  data->__count = Qnil;
  data->__offset = Qnil;
  data->__condition = Qnil;
  data->__value = Qnil;
  return Qnil;
}

static inline void libbin_unset_frame_state(VALUE self, uint8_t mode, cStructure_state_t *prev_state) {
  if (NIL_P(self))
    return;
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (!data) {
    if (prev_state)
      RTYPEDDATA_DATA(self) = prev_state;
    return;
  }
  if (data->on_heap && prev_state == data) {
    /* Manual __set_*_state was overridden or reused on heap; just clear fields */
    if (mode == 0 || mode == 2) {
      data->__input = Qnil;
      data->__input_big = Qnil;
    }
    if (mode == 1 || mode == 2) {
      data->__output = Qnil;
      data->__output_big = Qnil;
    }
    data->__parent = Qnil;
    data->__index = Qnil;
    data->__position = Qnil;
    data->__cur_position = Qnil;
    data->active_ctx = NULL;
    cStructure_restore_context(self);
    return;
  }
  uint8_t was_heap = data->on_heap;
  RTYPEDDATA_DATA(self) = prev_state;
  if (was_heap)
    xfree(data);
}

static void libbin_print_frame_error(VALUE self, VALUE field) {
  if (NIL_P(self))
    return;
  VALUE out = rb_funcall(mLibBin, id_output, 0);
  if (NIL_P(out))
    return;
  if (NIL_P(field)) {
    struct cStructure_state *data = cStructure_state_ptr(self);
    rb_funcall(out, id_print, 6,
      rb_obj_class(self),
      rb_str_new_cstr(": could not load fields, index: "),
      data ? data->__index : Qnil,
      rb_str_new_cstr(", current position: "),
      data ? data->__cur_position : Qnil,
      rb_str_new_cstr("\n"));
  } else {
    struct cField_data *field_data;
    TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
    rb_funcall(out, id_print, 6,
      rb_obj_class(self),
      rb_str_new_cstr(": "),
      field_data->name,
      rb_str_new_cstr("("),
      field_data->type,
      rb_str_new_cstr(")\n"));
  }
}

static void libbin_attach_error_context(
    VALUE exception,
    VALUE self,
    VALUE field,
    libbin_ctx_t *ctx,
    uint8_t mode,
    VALUE frame_index)
{
  if (NIL_P(self))
    return;
  if (!rb_obj_is_kind_of(exception, eLibBinError))
    return;
  if (!NIL_P(rb_attr_get(exception, id_ivar_structure)))
    return;

  rb_ivar_set(exception, id_ivar_structure, rb_obj_class(self));

  struct cField_data *fd = NULL;
  if (!NIL_P(field)) {
    TypedData_Get_Struct(field, struct cField_data, &cField_type, fd);
    rb_ivar_set(exception, id_ivar_field, fd->name);
  } else {
    rb_ivar_set(exception, id_ivar_field, Qnil);
  }

  if (NIL_P(rb_attr_get(exception, id_ivar_offset))) {
    VALUE off = Qnil;
    if (ctx) {
      libbin_io_t *bio = (mode == 1 && ctx->has_out)
        ? &ctx->out_io
        : (ctx->has_in ? &ctx->in_io : NULL);
      if (bio) {
        if (bio->kind != LIBBIN_IO_GENERIC || bio->non_seekable) {
          off = LL2NUM(bio->pos);
        } else {
          ptrdiff_t pos = 0;
          if (libbin_try_tell_io(bio->io, &pos))
            off = LL2NUM(pos);
        }
      }
    }
    if (NIL_P(off)) {
      struct cStructure_state *data = cStructure_state_ptr(self);
      if (data)
        off = !NIL_P(data->__cur_position) ? data->__cur_position : data->__position;
    }
    rb_ivar_set(exception, id_ivar_offset, off);
  }

  if (NIL_P(rb_attr_get(exception, id_ivar_index))) {
    struct cStructure_state *data = cStructure_state_ptr(self);
    VALUE idx = Qnil;
    if (fd && RTEST(fd->count) && data && !NIL_P(data->__iterator)) {
      idx = data->__iterator;
    } else if (data && !NIL_P(data->__index)) {
      idx = data->__index;
    } else if (!NIL_P(frame_index)) {
      idx = frame_index;
    }
    rb_ivar_set(exception, id_ivar_index, idx);
  }
}

static VALUE libbin_ctx_rescue(VALUE ctx_p, VALUE exception) {
  libbin_ctx_t *ctx = (libbin_ctx_t *)ctx_p;
  while (ctx->frame_depth > 0) {
    libbin_frame_t f = ctx->frames[ctx->frame_depth - 1];
    libbin_attach_error_context(exception, f.self, f.field, ctx, f.mode, f.index);
    libbin_print_frame_error(f.self, f.field);
    libbin_unset_frame_state(f.self, f.mode, f.prev_state);
    ctx->frame_depth--;
  }
  libbin_ctx_sync_to_ruby(ctx);
  rb_exc_raise(exception);
  return Qnil;
}

static VALUE libbin_ctx_ensure(VALUE ctx_p) {
  libbin_ctx_t *ctx = (libbin_ctx_t *)ctx_p;
  while (ctx->frame_depth > 0) {
    libbin_frame_t f = ctx->frames[--ctx->frame_depth];
    libbin_unset_frame_state(f.self, f.mode, f.prev_state);
  }
  libbin_ctx_sync_to_ruby(ctx);
  return Qnil;
}

static inline void libbin_ctx_init_load(libbin_ctx_t *ctx, VALUE input) {
  libbin_io_init(&ctx->in_io, input, 0);
  ctx->pending_index = Qnil;
  ctx->has_in = 1;
  ctx->has_out = 0;
  ctx->frame_depth = 0;
}

static inline void libbin_ctx_init_dump(libbin_ctx_t *ctx, VALUE output) {
  libbin_io_init(&ctx->out_io, output, 1);
  ctx->pending_index = Qnil;
  ctx->has_in = 0;
  ctx->has_out = 1;
  ctx->frame_depth = 0;
}

static inline void libbin_ctx_init_convert(libbin_ctx_t *ctx, VALUE input, VALUE output) {
  if (input == output) {
    libbin_io_init_generic(&ctx->in_io, input, 0);
    libbin_io_init_generic(&ctx->out_io, output, 1);
  } else {
    libbin_io_init(&ctx->in_io, input, 0);
    libbin_io_init(&ctx->out_io, output, 1);
  }
  ctx->pending_index = Qnil;
  ctx->has_in = 1;
  ctx->has_out = 1;
  ctx->frame_depth = 0;
}

static inline size_t libbin_ctx_push_frame(libbin_ctx_t *ctx, VALUE self, uint8_t mode, VALUE frame_index, cStructure_state_t *prev_state) {
  size_t depth = ctx->frame_depth;
  if (depth < LIBBIN_MAX_FRAMES) {
    ctx->frames[depth].self = self;
    ctx->frames[depth].field = Qnil;
    ctx->frames[depth].index = frame_index;
    ctx->frames[depth].prev_state = prev_state;
    ctx->frames[depth].mode = mode;
    ctx->frame_depth = depth + 1;
  }
  return depth;
}

static inline void libbin_ctx_pop_frame(libbin_ctx_t *ctx, size_t depth) {
  if (depth < LIBBIN_MAX_FRAMES)
    ctx->frame_depth = depth;
}

static VALUE cStructure_set_convert_state(int argc, VALUE *argv, VALUE self) {
  VALUE input, output, input_endian = Qnil, output_endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "2:", &input, &output, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[4];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_input_endian;
      kw_ids[1] = id_kw_output_endian;
      kw_ids[2] = id_kw_parent;
      kw_ids[3] = id_kw_index;
    }
    VALUE kw_vals[4] = { Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 4, kw_vals);
    if (kw_vals[0] != Qundef) input_endian = kw_vals[0];
    if (kw_vals[1] != Qundef) output_endian = kw_vals[1];
    if (kw_vals[2] != Qundef) parent = kw_vals[2];
    if (kw_vals[3] != Qundef) index = kw_vals[3];
  }
  VALUE klass = rb_obj_class(self);
  VALUE input_big = libbin_resolve_big(klass, input_endian);
  VALUE output_big = NIL_P(output_endian)
    ? (RTEST(input_big) ? Qfalse : Qtrue)
    : libbin_resolve_big(klass, output_endian);
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__input = input;
  data->__output = output;
  data->__input_big = input_big;
  data->__output_big = output_big;
  data->__parent = parent;
  data->__index = index;
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, output, 2);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    data->active_ctx = pctx;
    data->__position = LL2NUM(libbin_io_tell(&pctx->in_io));
  } else {
    ptrdiff_t pos = 0;
    data->active_ctx = NULL;
    data->__position = libbin_try_tell_io(input, &pos) ? LL2NUM(pos) : INT2FIX(0);
  }
  data->__cur_position = data->__position;
  return Qnil;
}

static inline VALUE cStructure_unset_state_mode(VALUE self, uint8_t mode) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (!data)
    return Qnil;
  if (data->active_ctx) {
    libbin_ctx_sync_to_ruby(data->active_ctx);
    data->active_ctx = NULL;
  }
  if (mode == 0 || mode == 2) {
    data->__input = Qnil;
    data->__input_big = Qnil;
  }
  if (mode == 1 || mode == 2) {
    data->__output = Qnil;
    data->__output_big = Qnil;
  }
  data->__parent = Qnil;
  data->__index = Qnil;
  data->__position = Qnil;
  data->__cur_position = Qnil;
  cStructure_restore_context(self);
  if (data->on_heap && NIL_P(data->__input) && NIL_P(data->__output)) {
    RTYPEDDATA_DATA(self) = NULL;
    xfree(data);
  }
  return Qnil;
}

static VALUE cStructure_unset_convert_state(VALUE self) {
  return cStructure_unset_state_mode(self, 2);
}

static VALUE cStructure_set_size_state(int argc, VALUE *argv, VALUE self) {
  VALUE previous_offset = INT2FIX(0), parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "0:", &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[3];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_previous_offset;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
    }
    VALUE kw_vals[3] = { Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 3, kw_vals);
    if (kw_vals[0] != Qundef && !NIL_P(kw_vals[0])) previous_offset = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
  }
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__parent = parent;
  data->__index = index;
  data->__position = previous_offset;
  data->__cur_position = data->__position;
  return Qnil;
}

static VALUE cStructure_unset_size_state(VALUE self) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (!data)
    return Qnil;
  data->__parent = Qnil;
  data->__index = Qnil;
  data->__position = Qnil;
  data->__cur_position = Qnil;
  cStructure_restore_context(self);
  if (data->on_heap && !data->active_ctx && NIL_P(data->__input) && NIL_P(data->__output)) {
    RTYPEDDATA_DATA(self) = NULL;
    xfree(data);
  }
  return Qnil;
}

static VALUE cStructure_set_load_state(int argc, VALUE *argv, VALUE self) {
  VALUE input, endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "1:", &input, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[3];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
    }
    VALUE kw_vals[3] = { Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 3, kw_vals);
    if (kw_vals[0] != Qundef) endian = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
  }
  VALUE input_big = libbin_resolve_big(rb_obj_class(self), endian);
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__input = input;
  data->__input_big = input_big;
  data->__parent = parent;
  data->__index = index;
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, Qnil, 0);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    data->active_ctx = pctx;
    data->__position = LL2NUM(libbin_io_tell(&pctx->in_io));
  } else {
    ptrdiff_t pos = 0;
    data->active_ctx = NULL;
    data->__position = libbin_try_tell_io(input, &pos) ? LL2NUM(pos) : INT2FIX(0);
  }
  data->__cur_position = data->__position;
  return Qnil;
}

static VALUE cStructure_unset_load_state(VALUE self) {
  return cStructure_unset_state_mode(self, 0);
}

static VALUE cStructure_set_dump_state(int argc, VALUE *argv, VALUE self) {
  VALUE output, endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "1:", &output, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[3];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
    }
    VALUE kw_vals[3] = { Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 3, kw_vals);
    if (kw_vals[0] != Qundef) endian = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
  }
  VALUE output_big = libbin_resolve_big(rb_obj_class(self), endian);
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  data->__output = output;
  data->__output_big = output_big;
  data->__parent = parent;
  data->__index = index;
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    data->active_ctx = pctx;
    data->__position = LL2NUM(libbin_io_tell(&pctx->out_io));
  } else {
    ptrdiff_t pos = 0;
    data->active_ctx = NULL;
    data->__position = libbin_try_tell_io(output, &pos) ? LL2NUM(pos) : INT2FIX(0);
  }
  data->__cur_position = data->__position;
  return Qnil;
}

static VALUE cStructure_unset_dump_state(VALUE self) {
  return cStructure_unset_state_mode(self, 1);
}

static inline VALUE cStructure_decode_expression_ctx(VALUE self, libbin_ctx_t *ctx, VALUE expression) {
  if (rb_obj_is_proc(expression)) {
    libbin_ctx_sync_to_ruby(ctx);
    VALUE res = rb_funcall_with_block(self, id_instance_exec, 0, NULL, expression);
    libbin_ctx_sync_from_ruby(ctx);
    return res;
  }
  return expression;
}

static VALUE cStructure_decode_expression(VALUE self, VALUE expression) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_expression_ctx(self, data ? data->active_ctx : NULL, expression);
}

NORETURN(static void cStructure_raise_validation_error(VALUE msg, ptrdiff_t field_start));
static void cStructure_raise_validation_error(VALUE msg, ptrdiff_t field_start) {
  VALUE exc = rb_exc_new_str(eLibBinValidationError, msg);
  if (field_start >= 0)
    rb_ivar_set(exc, id_ivar_offset, LL2NUM(field_start));
  rb_exc_raise(exc);
}

static inline VALUE cStructure_decode_expect_ctx(VALUE self, libbin_ctx_t *ctx, VALUE expect, VALUE val, ptrdiff_t field_start) {
  if (NIL_P(expect))
    return val;
  if (rb_obj_is_proc(expect)) {
    libbin_ctx_sync_to_ruby(ctx);
    VALUE ok = rb_funcall_with_block(self, id_instance_exec, 1, &val, expect);
    libbin_ctx_sync_from_ruby(ctx);
    if (!RTEST(ok))
      cStructure_raise_validation_error(rb_sprintf("could not validate field value: %+"PRIsVALUE, val), field_start);
  } else if (!RTEST(rb_equal(expect, val))) {
    cStructure_raise_validation_error(
      rb_sprintf("could not validate field value: %+"PRIsVALUE" expected: %+"PRIsVALUE, val, expect),
      field_start);
  }
  return val;
}

static VALUE cStructure_decode_expect(VALUE self, VALUE expect, VALUE val) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_expect_ctx(self, data ? data->active_ctx : NULL, expect, val, -1);
}

static inline VALUE cStructure_decode_seek_offset_ctx(
    VALUE self,
    libbin_ctx_t *ctx,
    VALUE offset,
    VALUE relative_offset,
    VALUE align,
    VALUE null_offset)
{
  struct cStructure_state *data = cStructure_state_ptr(self);
  if (!data)
    data = cStructure_ensure_heap_state(self);
  ptrdiff_t cur_pos;
  if (!RTEST(offset)) {
    if (!RTEST(align))
      return Qnil;
    if (ctx && ctx->has_in)
      cur_pos = libbin_io_tell(&ctx->in_io);
    else if (ctx && ctx->has_out)
      cur_pos = libbin_io_tell(&ctx->out_io);
    else if (RTEST(data->__input)) {
      ptrdiff_t pos = 0;
      cur_pos = libbin_try_tell_io(data->__input, &pos) ? pos : NUM2LL(data->__cur_position);
    } else if (RTEST(data->__output)) {
      ptrdiff_t pos = 0;
      cur_pos = libbin_try_tell_io(data->__output, &pos) ? pos : NUM2LL(data->__cur_position);
    } else
      cur_pos = NUM2LL(data->__cur_position);
    ptrdiff_t al = NUM2LL(align);
    ptrdiff_t pad;
    if ((pad = ((-cur_pos) & (al - 1))) == 0)
      return Qnil;
    cur_pos += pad;
  } else {
    VALUE off_val = cStructure_decode_expression_ctx(self, ctx, offset);
    if (NIL_P(off_val) || off_val == Qfalse)
      return Qfalse;
    cur_pos = NUM2LL(off_val);
    if (RTEST(null_offset) && cur_pos == NUM2LL(null_offset))
      return Qfalse;
    if (RTEST(relative_offset))
      cur_pos += NUM2LL(data->__position);
    if (RTEST(align)) {
      ptrdiff_t al = NUM2LL(align);
      cur_pos += (-cur_pos) & (al - 1);
    }
  }
  data->__cur_position = LL2NUM(cur_pos);
  if (ctx) {
    if (ctx->has_in)
      libbin_io_seek(&ctx->in_io, cur_pos);
    if (ctx->has_out)
      libbin_io_seek(&ctx->out_io, cur_pos);
  } else {
    if (RTEST(data->__input))
      rb_funcall(data->__input, id_seek, 1, data->__cur_position);
    if (RTEST(data->__output))
      rb_funcall(data->__output, id_seek, 1, data->__cur_position);
  }
  return data->__cur_position;
}

static VALUE cStructure_decode_seek_offset(
    VALUE self,
    VALUE offset,
    VALUE relative_offset,
    VALUE align,
    VALUE null_offset) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  libbin_ctx_t *ctx = data ? data->active_ctx : NULL;
  libbin_ctx_sync_from_ruby(ctx);
  VALUE res = cStructure_decode_seek_offset_ctx(self, ctx, offset, relative_offset, align, null_offset);
  libbin_ctx_sync_to_ruby(ctx);
  return res;
}

static inline VALUE cStructure_decode_condition_ctx(VALUE self, libbin_ctx_t *ctx, VALUE condition) {
  if (!RTEST(condition))
    return Qtrue;
  return cStructure_decode_expression_ctx(self, ctx, condition);
}

static VALUE cStructure_decode_condition(VALUE self, VALUE condition) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_condition_ctx(self, data ? data->active_ctx : NULL, condition);
}

static inline VALUE cStructure_decode_count_ctx(VALUE self, libbin_ctx_t *ctx, VALUE count) {
  if (!RTEST(count))
    return INT2FIX(1);
  return cStructure_decode_expression_ctx(self, ctx, count);
}

static VALUE cStructure_decode_count(VALUE self, VALUE count) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_count_ctx(self, data ? data->active_ctx : NULL, count);
}

static inline VALUE cStructure_decode_type_ctx(VALUE self, libbin_ctx_t *ctx, VALUE type) {
  return cStructure_decode_expression_ctx(self, ctx, type);
}

static VALUE cStructure_decode_type(VALUE self, VALUE type) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_type_ctx(self, data ? data->active_ctx : NULL, type);
}

static inline VALUE cStructure_decode_length_ctx(VALUE self, libbin_ctx_t *ctx, VALUE length) {
  if (NIL_P(length))
    return Qnil;
  return cStructure_decode_expression_ctx(self, ctx, length);
}

static VALUE cStructure_decode_length(VALUE self, VALUE length) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_length_ctx(self, data ? data->active_ctx : NULL, length);
}

static inline VALUE cStructure_decode_static_conditions_ctx(VALUE self, libbin_ctx_t *ctx, VALUE field) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  struct cField_data *field_data;
  TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
  data->__offset = Qnil;
  data->__condition = Qnil;
  data->__type = Qnil;
  data->__length = Qnil;
  data->__count = Qnil;
  if (!RTEST(field_data->sequence)) {
    data->__condition = cStructure_decode_condition_ctx(self, ctx, field_data->condition);
    if (!RTEST(data->__condition))
      return Qnil;
    data->__offset = cStructure_decode_seek_offset_ctx(self, ctx, field_data->offset, field_data->relative_offset, field_data->align, field_data->null_offset);
    if (data->__offset == Qfalse)
      return Qnil;
    data->__type = cStructure_decode_type_ctx(self, ctx, field_data->type);
    data->__length = cStructure_decode_length_ctx(self, ctx, field_data->length);
  }
  data->__count = cStructure_decode_count_ctx(self, ctx, field_data->count);
  return Qtrue;
}

static VALUE cStructure_decode_static_conditions(VALUE self, VALUE field) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_static_conditions_ctx(self, data ? data->active_ctx : NULL, field);
}

static inline VALUE cStructure_decode_dynamic_conditions_ctx(VALUE self, libbin_ctx_t *ctx, VALUE field) {
  struct cStructure_state *data;
  struct cField_data *field_data;
  TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
  if (!RTEST(field_data->sequence))
    return Qtrue;
  data = cStructure_ensure_heap_state(self);
  data->__offset = Qnil;
  data->__condition = Qnil;
  data->__type = Qnil;
  data->__length = Qnil;
  data->__condition = cStructure_decode_condition_ctx(self, ctx, field_data->condition);
  if (!RTEST(data->__condition))
    return Qfalse;
  data->__offset = cStructure_decode_seek_offset_ctx(self, ctx, field_data->offset, field_data->relative_offset, field_data->align, field_data->null_offset);
  if (data->__offset == Qfalse)
    return Qfalse;
  data->__type = cStructure_decode_type_ctx(self, ctx, field_data->type);
  data->__length = cStructure_decode_length_ctx(self, ctx, field_data->length);
  return Qtrue;
}

static VALUE cStructure_decode_dynamic_conditions(VALUE self, VALUE field) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  return cStructure_decode_dynamic_conditions_ctx(self, data ? data->active_ctx : NULL, field);
}

/* Forward declarations for mutually recursive Structure <-> Field fast paths */
static VALUE cStructure_load_fast(VALUE self, libbin_ctx_t *ctx, VALUE input_big, VALUE parent, VALUE index, uint32_t flags);
static VALUE cStructure_dump_fast(VALUE self, libbin_ctx_t *ctx, VALUE output_big, VALUE parent, VALUE index, uint32_t flags);
static VALUE cStructure_convert_fast(VALUE self, libbin_ctx_t *ctx, VALUE input_big, VALUE output_big, VALUE parent, VALUE index, uint32_t flags);
static VALUE cStructure_singl_load_ctx(VALUE klass, libbin_ctx_t *ctx, VALUE input_big, VALUE parent, VALUE index, VALUE length, uint32_t flags);
static VALUE cStructure_singl_dump_ctx(VALUE klass, VALUE value, libbin_ctx_t *ctx, VALUE output_big, VALUE parent, VALUE index, VALUE length, uint32_t flags);
static VALUE cStructure_singl_convert_ctx(VALUE klass, libbin_ctx_t *ctx, VALUE input_big, VALUE output_big, VALUE parent, VALUE index, VALUE length, uint32_t flags);

static inline VALUE libbin_leaf_value_load(struct cField_data *fd, libbin_io_t *io, int ibig, VALUE length) {
  if (fd->leaf_kind == LEAF_SCALAR)
    return libbin_scalar_load_fast((libbin_scalar_kind_t)fd->scalar_kind, io, ibig, length);
  if (fd->leaf_kind == LEAF_ENUM) {
    VALUE raw = libbin_scalar_load_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, io, ibig, length);
    VALUE map_to = rb_attr_get(fd->type, id_ivar_map_to);
    if (!RTEST(length))
      return rb_hash_lookup2(map_to, raw, raw);
    long n = RARRAY_LEN(raw);
    for (long i = 0; i < n; i++) {
      VALUE elem = RARRAY_AREF(raw, i);
      rb_ary_store(raw, i, rb_hash_lookup2(map_to, elem, elem));
    }
    return raw;
  }
  if (fd->leaf_kind == LEAF_BITFIELD) {
    VALUE raw = libbin_scalar_load_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, io, ibig, length);
    VALUE klass = fd->type;
    int use_alloc = fd->bf_use_alloc;
    if (!RTEST(length)) {
      VALUE bf = use_alloc ? rb_obj_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      rb_funcall(bf, id___set_value, 1, raw);
      return bf;
    }
    long n = RARRAY_LEN(raw);
    for (long i = 0; i < n; i++) {
      VALUE bf = use_alloc ? rb_obj_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      rb_funcall(bf, id___set_value, 1, RARRAY_AREF(raw, i));
      rb_ary_store(raw, i, bf);
    }
    return raw;
  }
  return Qnil;
}

static inline void libbin_leaf_value_dump(struct cField_data *fd, VALUE val, libbin_io_t *io, int obig, VALUE length) {
  if (fd->leaf_kind == LEAF_SCALAR) {
    libbin_scalar_dump_fast((libbin_scalar_kind_t)fd->scalar_kind, val, io, obig, length);
    return;
  }
  if (fd->leaf_kind == LEAF_ENUM) {
    VALUE map_from = rb_attr_get(fd->type, id_ivar_map_from);
    if (!RTEST(length)) {
      VALUE enc = rb_hash_lookup2(map_from, val, val);
      libbin_scalar_dump_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, enc, io, obig, Qnil);
      return;
    }
    Check_Type(val, T_ARRAY);
    long n = (length == sym_eof) ? RARRAY_LEN(val) : NUM2LONG(length);
    if (n < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n);
    if (RARRAY_LEN(val) < n)
      rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", RARRAY_LEN(val), n);
    VALUE tmp = rb_ary_new_capa(n);
    for (long i = 0; i < n; i++) {
      VALUE elem = RARRAY_AREF(val, i);
      rb_ary_push(tmp, rb_hash_lookup2(map_from, elem, elem));
    }
    libbin_scalar_dump_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, tmp, io, obig, length);
    RB_GC_GUARD(tmp);
    return;
  }
  if (fd->leaf_kind == LEAF_BITFIELD) {
    if (!RTEST(length)) {
      VALUE raw = rb_funcall(val, id___get_value, 0);
      libbin_scalar_dump_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, raw, io, obig, Qnil);
      return;
    }
    Check_Type(val, T_ARRAY);
    long n = (length == sym_eof) ? RARRAY_LEN(val) : NUM2LONG(length);
    if (n < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", n);
    if (RARRAY_LEN(val) < n)
      rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", RARRAY_LEN(val), n);
    VALUE tmp = rb_ary_new_capa(n);
    for (long i = 0; i < n; i++) {
      VALUE raw = rb_funcall(RARRAY_AREF(val, i), id___get_value, 0);
      rb_ary_push(tmp, raw);
    }
    libbin_scalar_dump_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, tmp, io, obig, length);
    RB_GC_GUARD(tmp);
  }
}

static inline VALUE libbin_leaf_value_convert(struct cField_data *fd, libbin_io_t *in_io, libbin_io_t *out_io, int ibig, int obig, VALUE length) {
  if (fd->leaf_kind == LEAF_SCALAR)
    return libbin_scalar_convert_fast((libbin_scalar_kind_t)fd->scalar_kind, in_io, out_io, ibig, obig, length);
  if (fd->leaf_kind == LEAF_ENUM) {
    VALUE raw = libbin_scalar_convert_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, in_io, out_io, ibig, obig, length);
    VALUE map_to = rb_attr_get(fd->type, id_ivar_map_to);
    if (!RTEST(length))
      return rb_hash_lookup2(map_to, raw, raw);
    long n = RARRAY_LEN(raw);
    for (long i = 0; i < n; i++) {
      VALUE elem = RARRAY_AREF(raw, i);
      rb_ary_store(raw, i, rb_hash_lookup2(map_to, elem, elem));
    }
    return raw;
  }
  if (fd->leaf_kind == LEAF_BITFIELD) {
    VALUE raw = libbin_scalar_convert_fast((libbin_scalar_kind_t)fd->leaf_scalar_kind, in_io, out_io, ibig, obig, length);
    VALUE klass = fd->type;
    int use_alloc = fd->bf_use_alloc;
    if (!RTEST(length)) {
      VALUE bf = use_alloc ? rb_obj_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      rb_funcall(bf, id___set_value, 1, raw);
      return bf;
    }
    long n = RARRAY_LEN(raw);
    for (long i = 0; i < n; i++) {
      VALUE bf = use_alloc ? rb_obj_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      rb_funcall(bf, id___set_value, 1, RARRAY_AREF(raw, i));
      rb_ary_store(raw, i, bf);
    }
    return raw;
  }
  return Qnil;
}

static inline VALUE dispatch_type_load(
    VALUE self,
    struct cStructure_state *data,
    libbin_ctx_t *ctx,
    VALUE type,
    uint8_t known_scalar,
    uint8_t known_struct,
    VALUE iterator,
    VALUE length)
{
  if (ctx && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    libbin_scalar_kind_t sk = known_scalar ? (libbin_scalar_kind_t)known_scalar : libbin_lookup_scalar_kind(type);
    if (sk != SCALAR_NONE)
      return libbin_scalar_load_fast(sk, &ctx->in_io, RTEST(data->__input_big), length);
  }
  int is_struct = known_struct || (RB_TYPE_P(type, T_CLASS) && RTEST(rb_class_inherited_p(type, cStructure)));
  VALUE ib = data->__input_big;
  if (is_struct) {
    VALUE child_big = rb_attr_get(type, id___endian);
    if (!NIL_P(child_big))
      ib = child_big;
    if (ctx) {
      uint32_t tflags = libbin_get_structure_flags(type);
      if (!(tflags & LIBBIN_OVR_SINGL_LOAD))
        return cStructure_singl_load_ctx(type, ctx, ib, self, iterator, length, tflags);
    }
  }
  libbin_ctx_sync_to_ruby(ctx);
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(ib));
  rb_hash_aset(kw, ID2SYM(id_kw_parent), self);
  if (!NIL_P(iterator)) rb_hash_aset(kw, ID2SYM(id_kw_index), iterator);
  if (!NIL_P(length))   rb_hash_aset(kw, ID2SYM(id_kw_length), length);
  VALUE argv[2] = { data->__input, kw };
  VALUE res = rb_funcallv_kw(type, id_load, 2, argv, RB_PASS_KEYWORDS);
  libbin_ctx_sync_from_ruby(ctx);
  return res;
}

static inline void dispatch_type_dump(
    VALUE self,
    struct cStructure_state *data,
    libbin_ctx_t *ctx,
    VALUE type,
    uint8_t known_scalar,
    uint8_t known_struct,
    VALUE val,
    VALUE iterator,
    VALUE length)
{
  if (ctx && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    libbin_scalar_kind_t sk = known_scalar ? (libbin_scalar_kind_t)known_scalar : libbin_lookup_scalar_kind(type);
    if (sk != SCALAR_NONE) {
      libbin_scalar_dump_fast(sk, val, &ctx->out_io, RTEST(data->__output_big), length);
      return;
    }
  }
  int is_struct = known_struct || (RB_TYPE_P(type, T_CLASS) && RTEST(rb_class_inherited_p(type, cStructure)));
  VALUE ob = data->__output_big;
  if (is_struct) {
    VALUE child_big = rb_attr_get(type, id___endian);
    if (!NIL_P(child_big))
      ob = child_big;
    if (ctx) {
      uint32_t tflags = libbin_get_structure_flags(type);
      if (!(tflags & LIBBIN_OVR_SINGL_DUMP)) {
        cStructure_singl_dump_ctx(type, val, ctx, ob, self, iterator, length, tflags);
        return;
      }
    }
  }
  libbin_ctx_sync_to_ruby(ctx);
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(ob));
  rb_hash_aset(kw, ID2SYM(id_kw_parent), self);
  if (!NIL_P(iterator)) rb_hash_aset(kw, ID2SYM(id_kw_index), iterator);
  if (!NIL_P(length))   rb_hash_aset(kw, ID2SYM(id_kw_length), length);
  VALUE argv[3] = { val, data->__output, kw };
  rb_funcallv_kw(type, id_dump, 3, argv, RB_PASS_KEYWORDS);
  libbin_ctx_sync_from_ruby(ctx);
}

static inline VALUE dispatch_type_convert(
    VALUE self,
    struct cStructure_state *data,
    libbin_ctx_t *ctx,
    VALUE type,
    uint8_t known_scalar,
    uint8_t known_struct,
    VALUE iterator,
    VALUE length)
{
  if (ctx && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    libbin_scalar_kind_t sk = known_scalar ? (libbin_scalar_kind_t)known_scalar : libbin_lookup_scalar_kind(type);
    if (sk != SCALAR_NONE)
      return libbin_scalar_convert_fast(sk, &ctx->in_io, &ctx->out_io, RTEST(data->__input_big), RTEST(data->__output_big), length);
  }
  int is_struct = known_struct || (RB_TYPE_P(type, T_CLASS) && RTEST(rb_class_inherited_p(type, cStructure)));
  VALUE ib = data->__input_big;
  VALUE ob = data->__output_big;
  if (is_struct) {
    VALUE child_big = rb_attr_get(type, id___endian);
    if (!NIL_P(child_big))
      ib = child_big;
    if (ctx) {
      uint32_t tflags = libbin_get_structure_flags(type);
      if (!(tflags & LIBBIN_OVR_SINGL_CONVERT))
        return cStructure_singl_convert_ctx(type, ctx, ib, ob, self, iterator, length, tflags);
    }
  }
  libbin_ctx_sync_to_ruby(ctx);
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_input_endian), libbin_big_to_endian_sym(ib));
  rb_hash_aset(kw, ID2SYM(id_kw_output_endian), libbin_big_to_endian_sym(ob));
  rb_hash_aset(kw, ID2SYM(id_kw_parent), self);
  if (!NIL_P(iterator)) rb_hash_aset(kw, ID2SYM(id_kw_index), iterator);
  if (!NIL_P(length))   rb_hash_aset(kw, ID2SYM(id_kw_length), length);
  VALUE argv[3] = { data->__input, data->__output, kw };
  VALUE res = rb_funcallv_kw(type, id_convert, 3, argv, RB_PASS_KEYWORDS);
  libbin_ctx_sync_from_ruby(ctx);
  return res;
}

static inline int libbin_io_eof_with_align(libbin_io_t *io, VALUE align) {
  if (libbin_io_eof(io))
    return 1;
  if (RTEST(align)) {
    ptrdiff_t al = NUM2LL(align);
    if (al > 1) {
      ptrdiff_t cur = libbin_io_tell(io);
      ptrdiff_t pad = (-cur) & (al - 1);
      if (pad > 0) {
        if (io->end_limit >= 0 && cur + pad >= io->end_limit)
          return 1;
        if ((io->kind == LIBBIN_IO_STRINGIO || io->kind == LIBBIN_IO_STRING) &&
            cur + pad >= libbin_io_effective_end(io, (size_t)RSTRING_LEN(io->buf_str)))
          return 1;
#ifdef LIBBIN_HAVE_IO_BUFFER
        if (io->kind == LIBBIN_IO_BUFFER) {
          void *raw_base = NULL;
          size_t size = 0;
          rb_io_buffer_get_bytes(io->io, &raw_base, &size);
          if (!raw_base || cur + pad >= libbin_io_effective_end(io, size))
            return 1;
        }
#endif
      }
    }
  }
  return 0;
}

struct libbin_read_field_args {
  VALUE self;
  libbin_ctx_t *ctx;
  struct cStructure_state *data;
  struct cField_data *field_data;
  VALUE field;
  ptrdiff_t prev_limit;
  int has_window;
  int is_convert;
};

static VALUE cStructure_read_field_body(VALUE p) {
  struct libbin_read_field_args *a = (struct libbin_read_field_args *)p;
  VALUE self = a->self;
  libbin_ctx_t *ctx = a->ctx;
  struct cStructure_state *data = a->data;
  struct cField_data *field_data = a->field_data;
  VALUE field = a->field;
  int is_convert = a->is_convert;
  VALUE res;

  if (data->__count == sym_eof) {
    if (!ctx || !ctx->has_in)
      rb_raise(eLibBinError, "count: :eof requires an active input context");
    res = rb_ary_new();
    VALUE seq_align = RTEST(field_data->sequence) ? field_data->align : Qnil;
    long i = 0;
    while (!libbin_io_eof_with_align(&ctx->in_io, seq_align)) {
      ptrdiff_t before_pos = libbin_io_tell(&ctx->in_io);
      data->__iterator = LONG2NUM(i);
      if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
        ptrdiff_t field_start = !NIL_P(field_data->expect) ? libbin_io_tell(&ctx->in_io) : -1;
        data->__value = is_convert
          ? dispatch_type_convert(self, data, ctx, data->__type,
              field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length)
          : dispatch_type_load(self, data, ctx, data->__type,
              field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length);
        rb_ary_push(res,
          cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start));
      } else {
        rb_ary_push(res, Qnil);
      }
      ptrdiff_t after_pos = libbin_io_tell(&ctx->in_io);
      if (after_pos <= before_pos)
        rb_raise(eLibBinError, "count: :eof iteration did not advance input stream");
      i++;
    }
  } else if (RTEST(field_data->count)) {
    long count = NUM2LONG(data->__count);
    if (count < 0)
      rb_raise(rb_eArgError, "count must be non-negative: %ld", count);
    res = rb_ary_new_capa(count);

    for (long i = 0; i < count; i++) {
      data->__iterator = LONG2NUM(i);
      if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
        ptrdiff_t field_start = (!NIL_P(field_data->expect) && ctx && ctx->has_in) ? libbin_io_tell(&ctx->in_io) : -1;
        data->__value = is_convert
          ? dispatch_type_convert(self, data, ctx, data->__type,
              field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length)
          : dispatch_type_load(self, data, ctx, data->__type,
              field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length);
        rb_ary_store(res, i,
          cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start));
      } else
        rb_ary_store(res, i, Qnil);
    }
  } else {
    data->__iterator = INT2FIX(0);
    if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
      ptrdiff_t field_start = (!NIL_P(field_data->expect) && ctx && ctx->has_in) ? libbin_io_tell(&ctx->in_io) : -1;
      data->__value = is_convert
        ? dispatch_type_convert(self, data, ctx, data->__type,
            field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length)
        : dispatch_type_load(self, data, ctx, data->__type,
            field_data->scalar_kind, field_data->type_is_struct, data->__iterator, data->__length);
      res = cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start);
    } else
      res = Qnil;
  }
  return res;
}

static VALUE cStructure_read_field_ensure(VALUE p) {
  struct libbin_read_field_args *a = (struct libbin_read_field_args *)p;
  if (a->has_window && a->ctx && a->ctx->has_in)
    a->ctx->in_io.end_limit = a->prev_limit;
  return Qnil;
}

static inline VALUE cStructure_read_field_ctx(VALUE self, libbin_ctx_t *ctx, VALUE field, int is_convert) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  struct cField_data *field_data;
  TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);

  if (field_data->is_static_simple && ctx) {
    return is_convert
      ? dispatch_type_convert(self, data, ctx, field_data->type,
          field_data->scalar_kind, field_data->type_is_struct, INT2FIX(0), field_data->length)
      : dispatch_type_load(self, data, ctx, field_data->type,
          field_data->scalar_kind, field_data->type_is_struct, INT2FIX(0), field_data->length);
  }

  if (field_data->count_uses_bulk && ctx) {
    VALUE count_val = cStructure_decode_expression_ctx(self, ctx, field_data->count);
    if (RTEST(field_data->align))
      cStructure_decode_seek_offset_ctx(self, ctx, Qnil, field_data->relative_offset, field_data->align, field_data->null_offset);
    if (count_val != sym_eof) {
      long count = NUM2LONG(count_val);
      if (count < 0)
        rb_raise(rb_eArgError, "count must be non-negative: %ld", count);
      count_val = LONG2NUM(count);
    }
    if (field_data->leaf_kind != LEAF_NONE && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      if (!is_convert && ctx->has_in) {
        size_t elem_bytes = field_data->scalar_kind != SCALAR_NONE
          ? libbin_scalar_elem_size((libbin_scalar_kind_t)field_data->scalar_kind)
          : (field_data->leaf_scalar_kind != SCALAR_NONE ? libbin_scalar_elem_size((libbin_scalar_kind_t)field_data->leaf_scalar_kind) : 0);
        size_t rem = 0;
        if (elem_bytes > 0 && libbin_io_remaining_bytes(&ctx->in_io, &rem)) {
          if (count_val == sym_eof) {
            size_t tail = rem % elem_bytes;
            if (tail != 0) {
              long completed = (long)(rem / elem_bytes);
              if (completed > 0)
                libbin_io_skip_read(&ctx->in_io, (size_t)completed * elem_bytes);
              data->__iterator = LONG2NUM(completed);
              rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", tail, elem_bytes);
            }
          } else {
            long cnt = NUM2LONG(count_val);
            if (cnt > 0 && rem / elem_bytes < (size_t)cnt) {
              long completed = (long)(rem / elem_bytes);
              size_t rem_tail = rem - (size_t)completed * elem_bytes;
              if (completed > 0)
                libbin_io_skip_read(&ctx->in_io, (size_t)completed * elem_bytes);
              data->__iterator = LONG2NUM(completed);
              rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", rem_tail, elem_bytes);
            }
          }
        }
      }
      if (field_data->leaf_kind == LEAF_SCALAR) {
        return is_convert
          ? libbin_scalar_convert_fast((libbin_scalar_kind_t)field_data->scalar_kind, &ctx->in_io, &ctx->out_io, RTEST(data->__input_big), RTEST(data->__output_big), count_val)
          : libbin_scalar_load_fast((libbin_scalar_kind_t)field_data->scalar_kind, &ctx->in_io, RTEST(data->__input_big), count_val);
      }
      uint32_t pflags = libbin_get_structure_flags(rb_obj_class(self));
      if (pflags & LIBBIN_LEAF_TYPES_VALID) {
        return is_convert
          ? libbin_leaf_value_convert(field_data, &ctx->in_io, &ctx->out_io, RTEST(data->__input_big), RTEST(data->__output_big), count_val)
          : libbin_leaf_value_load(field_data, &ctx->in_io, RTEST(data->__input_big), count_val);
      }
    }
    return is_convert
      ? dispatch_type_convert(self, data, ctx, field_data->type,
          field_data->scalar_kind, field_data->type_is_struct, Qnil, count_val)
      : dispatch_type_load(self, data, ctx, field_data->type,
          field_data->scalar_kind, field_data->type_is_struct, Qnil, count_val);
  }

  if (NIL_P(cStructure_decode_static_conditions_ctx(self, ctx, field)))
    return Qnil;

  long long bs = -1;
  ptrdiff_t bs_start = 0;
  ptrdiff_t prev_limit = -1;
  int has_bs = 0;
  if (!NIL_P(field_data->byte_size)) {
    VALUE bs_val = cStructure_decode_expression_ctx(self, ctx, field_data->byte_size);
    if (!NIL_P(bs_val) && bs_val != Qfalse) {
      bs = NUM2LL(bs_val);
      if (bs < 0)
        rb_raise(rb_eArgError, "byte_size must be non-negative: %lld", bs);
      has_bs = 1;
    }
  }

  struct libbin_read_field_args args = { self, ctx, data, field_data, field, -1, 0, is_convert };
  VALUE res;
  if (has_bs && ctx && ctx->has_in) {
    bs_start = libbin_io_tell(&ctx->in_io);
    prev_limit = ctx->in_io.end_limit;
    args.prev_limit = prev_limit;
    args.has_window = 1;
    ptrdiff_t new_limit = bs_start + (ptrdiff_t)bs;
    if (prev_limit >= 0 && new_limit > prev_limit)
      new_limit = prev_limit;
    ctx->in_io.end_limit = new_limit;
    res = rb_ensure(cStructure_read_field_body, (VALUE)&args, cStructure_read_field_ensure, (VALUE)&args);
    ptrdiff_t cur = libbin_io_tell(&ctx->in_io);
    ptrdiff_t target = bs_start + (ptrdiff_t)bs;
    if (cur < target) {
      if (is_convert)
        libbin_copy_bytes(&ctx->in_io, &ctx->out_io, (size_t)(target - cur));
      else
        libbin_io_skip_read(&ctx->in_io, (size_t)(target - cur));
    } else if (cur > target) {
      rb_raise(eLibBinError, "field exceeded byte_size %lld (consumed %td bytes)", bs, cur - bs_start);
    }
  } else {
    res = cStructure_read_field_body((VALUE)&args);
  }

  cStructure_restore_context(self);
  return res;
}

static inline VALUE cStructure_convert_field_ctx(VALUE self, libbin_ctx_t *ctx, VALUE field) {
  return cStructure_read_field_ctx(self, ctx, field, 1);
}

static VALUE cStructure_convert_field(VALUE self, VALUE field) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  libbin_ctx_t *ctx = data ? data->active_ctx : NULL;
  libbin_ctx_sync_from_ruby(ctx);
  VALUE res = cStructure_convert_field_ctx(self, ctx, field);
  libbin_ctx_sync_to_ruby(ctx);
  return res;
}

static inline VALUE cStructure_load_field_ctx(VALUE self, libbin_ctx_t *ctx, VALUE field) {
  return cStructure_read_field_ctx(self, ctx, field, 0);
}

static VALUE cStructure_load_field(VALUE self, VALUE field) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  libbin_ctx_t *ctx = data ? data->active_ctx : NULL;
  libbin_ctx_sync_from_ruby(ctx);
  VALUE res = cStructure_load_field_ctx(self, ctx, field);
  libbin_ctx_sync_to_ruby(ctx);
  return res;
}

static inline VALUE cStructure_dump_field_ctx(VALUE self, libbin_ctx_t *ctx, VALUE values, VALUE field) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  struct cField_data *field_data;
  TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);

  if (field_data->is_static_simple && ctx) {
    dispatch_type_dump(self, data, ctx, field_data->type,
      field_data->scalar_kind, field_data->type_is_struct, values, INT2FIX(0), field_data->length);
    return Qnil;
  }

  if (field_data->count_uses_bulk && ctx) {
    VALUE count_val = cStructure_decode_expression_ctx(self, ctx, field_data->count);
    if (RTEST(field_data->align))
      cStructure_decode_seek_offset_ctx(self, ctx, Qnil, field_data->relative_offset, field_data->align, field_data->null_offset);
    if (count_val != sym_eof) {
      long count = NUM2LONG(count_val);
      if (count < 0)
        rb_raise(rb_eArgError, "count must be non-negative: %ld", count);
      count_val = LONG2NUM(count);
    }
    if (field_data->leaf_kind != LEAF_NONE && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      if (field_data->leaf_kind == LEAF_SCALAR) {
        libbin_scalar_dump_fast((libbin_scalar_kind_t)field_data->scalar_kind, values, &ctx->out_io, RTEST(data->__output_big), count_val);
        return Qnil;
      }
      uint32_t pflags = libbin_get_structure_flags(rb_obj_class(self));
      if (pflags & LIBBIN_LEAF_TYPES_VALID) {
        libbin_leaf_value_dump(field_data, values, &ctx->out_io, RTEST(data->__output_big), count_val);
        return Qnil;
      }
    }
    dispatch_type_dump(self, data, ctx, field_data->type,
      field_data->scalar_kind, field_data->type_is_struct, values, Qnil, count_val);
    return Qnil;
  }

  if (NIL_P(cStructure_decode_static_conditions_ctx(self, ctx, field)))
    return Qnil;

  long long bs = -1;
  ptrdiff_t bs_start = 0;
  int has_bs = 0;
  if (!NIL_P(field_data->byte_size)) {
    VALUE bs_val = cStructure_decode_expression_ctx(self, ctx, field_data->byte_size);
    if (!NIL_P(bs_val) && bs_val != Qfalse) {
      bs = NUM2LL(bs_val);
      if (bs < 0)
        rb_raise(rb_eArgError, "byte_size must be non-negative: %lld", bs);
      has_bs = 1;
      if (ctx && ctx->has_out)
        bs_start = libbin_io_tell(&ctx->out_io);
    }
  }

  if (data->__count == sym_eof) {
    long count = 0;
    if (!NIL_P(field_data->name) || !NIL_P(values)) {
      Check_Type(values, T_ARRAY);
      count = RARRAY_LEN(values);
    }
    for (long i = 0; i < count; i++) {
      data->__iterator = LONG2NUM(i);
      if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
        ptrdiff_t field_start = (!NIL_P(field_data->expect) && ctx && ctx->has_out) ? libbin_io_tell(&ctx->out_io) : -1;
        data->__value = (NIL_P(field_data->name) && NIL_P(values)) ? Qnil : rb_ary_entry(values, i);
        cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start);
        dispatch_type_dump(self, data, ctx, data->__type,
          field_data->scalar_kind, field_data->type_is_struct, data->__value, data->__iterator, data->__length);
      }
    }
  } else if (RTEST(field_data->count)) {
    long count = NUM2LONG(data->__count);
    if (count < 0)
      rb_raise(rb_eArgError, "count must be non-negative: %ld", count);
    if (!NIL_P(field_data->name) || !NIL_P(values)) {
      Check_Type(values, T_ARRAY);
      if (RARRAY_LEN(values) < count)
        rb_raise(rb_eArgError, "array too short for count: got %ld needed %ld", RARRAY_LEN(values), count);
    }

    for (long i = 0; i < count; i++) {
      data->__iterator = LONG2NUM(i);
      if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
        ptrdiff_t field_start = (!NIL_P(field_data->expect) && ctx && ctx->has_out) ? libbin_io_tell(&ctx->out_io) : -1;
        data->__value = (NIL_P(field_data->name) && NIL_P(values)) ? Qnil : rb_ary_entry(values, i);
        cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start);
        dispatch_type_dump(self, data, ctx, data->__type,
          field_data->scalar_kind, field_data->type_is_struct, data->__value, data->__iterator, data->__length);
      }
    }
  } else {
    data->__iterator = INT2FIX(0);
    if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, ctx, field))) {
      ptrdiff_t field_start = (!NIL_P(field_data->expect) && ctx && ctx->has_out) ? libbin_io_tell(&ctx->out_io) : -1;
      data->__value = values;
      cStructure_decode_expect_ctx(self, ctx, field_data->expect, data->__value, field_start);
      dispatch_type_dump(self, data, ctx, data->__type,
        field_data->scalar_kind, field_data->type_is_struct, data->__value, data->__iterator, data->__length);
    }
  }

  if (has_bs && ctx && ctx->has_out) {
    ptrdiff_t cur = libbin_io_tell(&ctx->out_io);
    ptrdiff_t target = bs_start + (ptrdiff_t)bs;
    if (cur < target)
      libbin_io_write_zeros(&ctx->out_io, (size_t)(target - cur));
    else if (cur > target)
      rb_raise(eLibBinError, "field exceeded byte_size %lld (consumed %td bytes)", bs, cur - bs_start);
  }
  cStructure_restore_context(self);
  return Qnil;
}

static VALUE cStructure_dump_field(VALUE self, VALUE values, VALUE field) {
  struct cStructure_state *data = cStructure_state_ptr(self);
  libbin_ctx_t *ctx = data ? data->active_ctx : NULL;
  libbin_ctx_sync_from_ruby(ctx);
  VALUE res = cStructure_dump_field_ctx(self, ctx, values, field);
  libbin_ctx_sync_to_ruby(ctx);
  return res;
}

static inline VALUE cStructure_shape_field(
    VALUE self,
    VALUE values,
    VALUE kind,
    VALUE field)
{
  VALUE res = Qnil;
  struct cStructure_state *data;
  struct cField_data *field_data;
  if (NIL_P(cStructure_decode_static_conditions_ctx(self, NULL, field)))
    return Qnil;
  data = cStructure_state_ptr(self);
  TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);

  long long bs = -1;
  ptrdiff_t bs_start = NUM2LL(data->__cur_position);
  if (!NIL_P(field_data->byte_size)) {
    VALUE bs_val = cStructure_decode_expression_ctx(self, NULL, field_data->byte_size);
    if (!NIL_P(bs_val) && bs_val != Qfalse) {
      bs = NUM2LL(bs_val);
      if (bs < 0)
        rb_raise(rb_eArgError, "byte_size must be non-negative: %lld", bs);
    }
  }

  if (RTEST(field_data->count)) {
    long count;
    if (data->__count == sym_eof) {
      count = 0;
      if (!NIL_P(field_data->name) || !NIL_P(values)) {
        Check_Type(values, T_ARRAY);
        count = RARRAY_LEN(values);
      }
    } else {
      count = NUM2LONG(data->__count);
      if (count < 0)
        rb_raise(rb_eArgError, "count must be non-negative: %ld", count);
      if (!NIL_P(field_data->name) || !NIL_P(values)) {
        Check_Type(values, T_ARRAY);
        if (RARRAY_LEN(values) < count)
          rb_raise(rb_eArgError, "array too short for count: got %ld needed %ld", RARRAY_LEN(values), count);
      }
    }
    res = rb_ary_new_capa(count);

    for (long i = 0; i < count; i++) {
      data->__iterator = LONG2NUM(i);
      if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, NULL, field))) {
        VALUE elem_val = (NIL_P(field_data->name) && NIL_P(values)) ? Qnil : rb_ary_entry(values, i);
        VALUE kw = rb_hash_new();
        rb_hash_aset(kw, ID2SYM(id_kw_previous_offset), data->__cur_position);
        rb_hash_aset(kw, ID2SYM(id_kw_kind), kind);
        rb_hash_aset(kw, ID2SYM(id_kw_parent), self);
        rb_hash_aset(kw, ID2SYM(id_kw_index), data->__iterator);
        if (!NIL_P(data->__length)) rb_hash_aset(kw, ID2SYM(id_kw_length), data->__length);
        VALUE argv[2] = { elem_val, kw };
        VALUE shape = rb_funcallv_kw(data->__type, id_shape, 2, argv, RB_PASS_KEYWORDS);
        rb_ary_store(res, i, shape);
        if (!NIL_P(shape)) {
          VALUE last = rb_funcall(shape, id_last, 0);
          if (RTEST(last)) {
            ptrdiff_t pos = NUM2LL(last);
            if (pos >= 0)
              data->__cur_position = LL2NUM(pos + 1);
          }
        }
      }
    }
    res = rb_class_new_instance(1, &res, kind);
  } else {
    data->__iterator = INT2FIX(0);
    if (RTEST(cStructure_decode_dynamic_conditions_ctx(self, NULL, field))) {
      VALUE kw = rb_hash_new();
      rb_hash_aset(kw, ID2SYM(id_kw_previous_offset), data->__cur_position);
      rb_hash_aset(kw, ID2SYM(id_kw_kind), kind);
      rb_hash_aset(kw, ID2SYM(id_kw_parent), self);
      rb_hash_aset(kw, ID2SYM(id_kw_index), data->__iterator);
      if (!NIL_P(data->__length)) rb_hash_aset(kw, ID2SYM(id_kw_length), data->__length);
      VALUE argv[2] = { values, kw };
      res = rb_funcallv_kw(data->__type, id_shape, 2, argv, RB_PASS_KEYWORDS);
      if (!NIL_P(res)) {
        VALUE last = rb_funcall(res, id_last, 0);
        if (RTEST(last)) {
          ptrdiff_t pos = NUM2LL(last);
          if (pos >= 0)
            data->__cur_position = LL2NUM(pos + 1);
        }
      }
    }
  }
  if (bs >= 0) {
    ptrdiff_t shape_end = bs_start + (ptrdiff_t)bs;
    if (NUM2LL(data->__cur_position) < shape_end)
      data->__cur_position = LL2NUM(shape_end);
  }
  cStructure_restore_context(self);
  return res;
}

struct fields_state {
  VALUE self;
  VALUE fields;
  VALUE field;
};

static VALUE cStructure_fields_rescue(VALUE state_p, VALUE exception) {
  struct fields_state *state = (struct fields_state *)state_p;
  libbin_attach_error_context(exception, state->self, state->field, NULL, 0, Qnil);
  libbin_print_frame_error(state->self, state->field);
  rb_exc_raise(exception);
  return state->self;
}

static void libbin_apply_stride(VALUE self, libbin_ctx_t *ctx, uint32_t flags, uint8_t mode, VALUE stride_expr) {
  long long stride_val = NUM2LL(cStructure_decode_expression_ctx(self, ctx, stride_expr));
  if (stride_val <= 0)
    return;
  struct cStructure_state *data = cStructure_state_ptr(self);
  ptrdiff_t start_pos = data ? NUM2LL(data->__position) : 0;
  ptrdiff_t target = start_pos + (ptrdiff_t)stride_val;
  if (mode == 0) {
    ptrdiff_t cur = libbin_io_tell(&ctx->in_io);
    if (cur < target) {
      libbin_io_skip_read(&ctx->in_io, (size_t)(target - cur));
    } else if (cur > target) {
      if (!ctx->in_io.non_seekable && (flags & LIBBIN_HAS_OFFSET_FIELD))
        libbin_io_seek(&ctx->in_io, target);
      else
        rb_raise(eLibBinError, "structure %"PRIsVALUE" exceeded stride %lld (consumed %td bytes)",
                 rb_obj_class(self), stride_val, cur - start_pos);
    }
  } else if (mode == 1) {
    ptrdiff_t cur = libbin_io_tell(&ctx->out_io);
    if (cur < target) {
      libbin_io_write_zeros(&ctx->out_io, (size_t)(target - cur));
    } else if (cur > target) {
      if (!ctx->out_io.non_seekable && (flags & LIBBIN_HAS_OFFSET_FIELD))
        libbin_io_seek(&ctx->out_io, target);
      else
        rb_raise(eLibBinError, "structure %"PRIsVALUE" exceeded stride %lld (consumed %td bytes)",
                 rb_obj_class(self), stride_val, cur - start_pos);
    }
  } else {
    ptrdiff_t cur = libbin_io_tell(&ctx->in_io);
    if (cur < target) {
      libbin_copy_bytes(&ctx->in_io, &ctx->out_io, (size_t)(target - cur));
    } else if (cur > target) {
      if (!ctx->in_io.non_seekable && !ctx->out_io.non_seekable && (flags & LIBBIN_HAS_OFFSET_FIELD)) {
        libbin_io_seek(&ctx->in_io, target);
        libbin_io_seek(&ctx->out_io, target);
      } else {
        rb_raise(eLibBinError, "structure %"PRIsVALUE" exceeded stride %lld (consumed %td bytes)",
                 rb_obj_class(self), stride_val, cur - start_pos);
      }
    }
  }
}

static inline void cStructure_load_fields_ctx(VALUE self, libbin_ctx_t *ctx, uint32_t flags, int push_frame, size_t cur_depth) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass) {
    flags |= LIBBIN_OVR_ACCESSORS | LIBBIN_OVR_LOAD_FIELD;
    flags &= ~LIBBIN_ALL_SCALAR_LEAF;
  }
  VALUE fields = rb_attr_get(klass, id_fields);
  int use_ivar = !(flags & LIBBIN_OVR_ACCESSORS);
  int use_fast_field = !(flags & LIBBIN_OVR_LOAD_FIELD);

  size_t depth = cur_depth;
  if (push_frame) {
    VALUE fidx = ctx->pending_index;
    ctx->pending_index = Qnil;
    depth = libbin_ctx_push_frame(ctx, self, 0, fidx, cStructure_state_ptr(self));
  }
  for (long i = 0; i < RARRAY_LEN(fields); i++) {
    VALUE field = rb_ary_entry(fields, i);
    if (depth < LIBBIN_MAX_FRAMES)
      ctx->frames[depth].field = field;
    struct cField_data *field_data;
    TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
    VALUE val;
    if (use_fast_field) {
      val = cStructure_load_field_ctx(self, ctx, field);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      val = rb_funcall(self, id___load_field, 1, field);
      libbin_ctx_sync_from_ruby(ctx);
    }
    if (!NIL_P(field_data->name)) {
      if (use_ivar) {
        rb_ivar_set(self, field_data->ivar, val);
      } else {
        libbin_ctx_sync_to_ruby(ctx);
        rb_funcall(self, field_data->setter, 1, val);
        libbin_ctx_sync_from_ruby(ctx);
      }
    }
  }
  if (flags & LIBBIN_HAS_STRIDE) {
    VALUE stride = rb_attr_get(klass, id_stride);
    if (RTEST(stride))
      libbin_apply_stride(self, ctx, flags, 0, stride);
  }
  if (push_frame)
    libbin_ctx_pop_frame(ctx, depth);
}

static inline void cStructure_dump_fields_ctx(VALUE self, libbin_ctx_t *ctx, uint32_t flags, int push_frame, size_t cur_depth) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass) {
    flags |= LIBBIN_OVR_ACCESSORS | LIBBIN_OVR_DUMP_FIELD;
    flags &= ~LIBBIN_ALL_SCALAR_LEAF;
  }
  VALUE fields = rb_attr_get(klass, id_fields);
  int use_ivar = !(flags & LIBBIN_OVR_ACCESSORS);
  int use_fast_field = !(flags & LIBBIN_OVR_DUMP_FIELD);

  size_t depth = cur_depth;
  if (push_frame) {
    VALUE fidx = ctx->pending_index;
    ctx->pending_index = Qnil;
    depth = libbin_ctx_push_frame(ctx, self, 1, fidx, cStructure_state_ptr(self));
  }
  for (long i = 0; i < RARRAY_LEN(fields); i++) {
    VALUE field = rb_ary_entry(fields, i);
    if (depth < LIBBIN_MAX_FRAMES)
      ctx->frames[depth].field = field;
    struct cField_data *field_data;
    TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
    VALUE val;
    if (NIL_P(field_data->name)) {
      val = Qnil;
    } else if (use_ivar) {
      val = rb_ivar_get(self, field_data->ivar);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      val = rb_funcall(self, field_data->getter, 0);
      libbin_ctx_sync_from_ruby(ctx);
    }
    if (use_fast_field) {
      cStructure_dump_field_ctx(self, ctx, val, field);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      rb_funcall(self, id___dump_field, 2, val, field);
      libbin_ctx_sync_from_ruby(ctx);
    }
  }
  if (flags & LIBBIN_HAS_STRIDE) {
    VALUE stride = rb_attr_get(klass, id_stride);
    if (RTEST(stride))
      libbin_apply_stride(self, ctx, flags, 1, stride);
  }
  if (push_frame)
    libbin_ctx_pop_frame(ctx, depth);
}

static inline void cStructure_convert_fields_ctx(VALUE self, libbin_ctx_t *ctx, uint32_t flags, int push_frame, size_t cur_depth) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass) {
    flags |= LIBBIN_OVR_ACCESSORS | LIBBIN_OVR_CONVERT_FIELD;
    flags &= ~LIBBIN_ALL_SCALAR_LEAF;
  }
  VALUE fields = rb_attr_get(klass, id_fields);
  int use_ivar = !(flags & LIBBIN_OVR_ACCESSORS);
  int use_fast_field = !(flags & LIBBIN_OVR_CONVERT_FIELD);

  size_t depth = cur_depth;
  if (push_frame) {
    VALUE fidx = ctx->pending_index;
    ctx->pending_index = Qnil;
    depth = libbin_ctx_push_frame(ctx, self, 2, fidx, cStructure_state_ptr(self));
  }
  for (long i = 0; i < RARRAY_LEN(fields); i++) {
    VALUE field = rb_ary_entry(fields, i);
    if (depth < LIBBIN_MAX_FRAMES)
      ctx->frames[depth].field = field;
    struct cField_data *field_data;
    TypedData_Get_Struct(field, struct cField_data, &cField_type, field_data);
    VALUE val;
    if (use_fast_field) {
      val = cStructure_convert_field_ctx(self, ctx, field);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      val = rb_funcall(self, id___convert_field, 1, field);
      libbin_ctx_sync_from_ruby(ctx);
    }
    if (!NIL_P(field_data->name)) {
      if (use_ivar) {
        rb_ivar_set(self, field_data->ivar, val);
      } else {
        libbin_ctx_sync_to_ruby(ctx);
        rb_funcall(self, field_data->setter, 1, val);
        libbin_ctx_sync_from_ruby(ctx);
      }
    }
  }
  if (flags & LIBBIN_HAS_STRIDE) {
    VALUE stride = rb_attr_get(klass, id_stride);
    if (RTEST(stride))
      libbin_apply_stride(self, ctx, flags, 2, stride);
  }
  if (push_frame)
    libbin_ctx_pop_frame(ctx, depth);
}

struct top_fields_args {
  VALUE self;
  libbin_ctx_t *ctx;
  uint32_t flags;
  uint8_t mode;
};

static VALUE top_fields_body(VALUE args_p) {
  struct top_fields_args *a = (struct top_fields_args *)args_p;
  if (a->mode == 0)
    cStructure_load_fields_ctx(a->self, a->ctx, a->flags, 1, 0);
  else if (a->mode == 1)
    cStructure_dump_fields_ctx(a->self, a->ctx, a->flags, 1, 0);
  else
    cStructure_convert_fields_ctx(a->self, a->ctx, a->flags, 1, 0);
  return a->self;
}

static VALUE top_fields_rescue_wrapper(VALUE args_p) {
  struct top_fields_args *a = (struct top_fields_args *)args_p;
  return rb_rescue(top_fields_body, args_p, libbin_ctx_rescue, (VALUE)a->ctx);
}

static VALUE top_fields_ensure(VALUE args_p) {
  struct top_fields_args *a = (struct top_fields_args *)args_p;
  struct cStructure_state *data = cStructure_state_ptr(a->self);
  if (data)
    data->active_ctx = NULL;
  return libbin_ctx_ensure((VALUE)a->ctx);
}

static VALUE cStructure_load_fields(VALUE self) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  uint32_t flags = libbin_get_structure_flags(rb_obj_class(self));
  if (data->active_ctx) {
    libbin_ctx_sync_from_ruby(data->active_ctx);
    cStructure_load_fields_ctx(self, data->active_ctx, flags, 1, 0);
    libbin_ctx_sync_to_ruby(data->active_ctx);
    return self;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_load(&ctx, data->__input);
  data->active_ctx = &ctx;
  struct top_fields_args args = { self, &ctx, flags, 0 };
  rb_ensure(top_fields_rescue_wrapper, (VALUE)&args, top_fields_ensure, (VALUE)&args);
  return self;
}

static VALUE cStructure_dump_fields(VALUE self) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  uint32_t flags = libbin_get_structure_flags(rb_obj_class(self));
  if (data->active_ctx) {
    libbin_ctx_sync_from_ruby(data->active_ctx);
    cStructure_dump_fields_ctx(self, data->active_ctx, flags, 1, 0);
    libbin_ctx_sync_to_ruby(data->active_ctx);
    return self;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_dump(&ctx, data->__output);
  data->active_ctx = &ctx;
  struct top_fields_args args = { self, &ctx, flags, 1 };
  rb_ensure(top_fields_rescue_wrapper, (VALUE)&args, top_fields_ensure, (VALUE)&args);
  return self;
}

static VALUE cStructure_convert_fields(VALUE self) {
  struct cStructure_state *data = cStructure_ensure_heap_state(self);
  uint32_t flags = libbin_get_structure_flags(rb_obj_class(self));
  if (data->active_ctx) {
    libbin_ctx_sync_from_ruby(data->active_ctx);
    cStructure_convert_fields_ctx(self, data->active_ctx, flags, 1, 0);
    libbin_ctx_sync_to_ruby(data->active_ctx);
    return self;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_convert(&ctx, data->__input, data->__output);
  data->active_ctx = &ctx;
  struct top_fields_args args = { self, &ctx, flags, 2 };
  rb_ensure(top_fields_rescue_wrapper, (VALUE)&args, top_fields_ensure, (VALUE)&args);
  return self;
}

struct shape_fields_state {
  VALUE self;
  VALUE fields;
  VALUE field;
  VALUE kind;
};

static VALUE cStructure_shape_fields_wrapper(VALUE state_p) {
  struct shape_fields_state *state = (struct shape_fields_state *)state_p;
  state->fields = rb_attr_get(rb_obj_class(state->self), id_fields);
  VALUE members = rb_hash_new();
  for (long i = 0; i < RARRAY_LEN(state->fields); i++) {
    state->field = rb_ary_entry(state->fields, i);
    struct cField_data *field_data;
    TypedData_Get_Struct(state->field, struct cField_data, &cField_type, field_data);
    if (NIL_P(field_data->name)) {
      VALUE sh = rb_funcall(state->self, id___shape_field, 3, Qnil, state->kind, state->field);
      if (!NIL_P(sh)) {
        VALUE pad_key = ID2SYM(rb_intern_str(rb_sprintf("__pad_%ld", i)));
        rb_hash_aset(members, pad_key, sh);
      }
    } else {
      rb_hash_aset(members, ID2SYM(field_data->getter),
          rb_funcall(state->self, id___shape_field, 3, rb_funcall(state->self, field_data->getter, 0), state->kind, state->field));
    }
  }
  return members;
}

static VALUE cStructure_shape_fields(VALUE self, VALUE kind) {
  struct shape_fields_state state = {self, Qnil, Qnil, kind};
  return rb_rescue(&cStructure_shape_fields_wrapper, (VALUE)&state,
                   &cStructure_fields_rescue, (VALUE)&state);
}

static inline VALUE libbin_call_inst_load_kw(VALUE obj, VALUE input, VALUE input_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(input_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[2] = { input, kw };
  return rb_funcallv_kw(obj, id___load, 2, argv, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_inst_dump_kw(VALUE obj, VALUE output, VALUE output_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(output_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[2] = { output, kw };
  return rb_funcallv_kw(obj, id___dump, 2, argv, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_inst_convert_kw(VALUE obj, VALUE input, VALUE output, VALUE input_big, VALUE output_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_input_endian), libbin_big_to_endian_sym(input_big));
  rb_hash_aset(kw, ID2SYM(id_kw_output_endian), libbin_big_to_endian_sym(output_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[3] = { input, output, kw };
  return rb_funcallv_kw(obj, id___convert, 3, argv, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_inst_shape_kw(VALUE obj, VALUE prev_off, VALUE parent, VALUE index, VALUE kind) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_previous_offset), prev_off);
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  rb_hash_aset(kw, ID2SYM(id_kw_kind), kind);
  return rb_funcallv_kw(obj, id___shape, 1, &kw, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_set_load_state_kw(VALUE obj, VALUE input, VALUE input_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(input_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[2] = { input, kw };
  return rb_funcallv_kw(obj, id___set_load_state, 2, argv, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_set_dump_state_kw(VALUE obj, VALUE output, VALUE output_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_endian), libbin_big_to_endian_sym(output_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[2] = { output, kw };
  return rb_funcallv_kw(obj, id___set_dump_state, 2, argv, RB_PASS_KEYWORDS);
}

static inline VALUE libbin_call_set_convert_state_kw(VALUE obj, VALUE input, VALUE output, VALUE input_big, VALUE output_big, VALUE parent, VALUE index) {
  VALUE kw = rb_hash_new();
  rb_hash_aset(kw, ID2SYM(id_kw_input_endian), libbin_big_to_endian_sym(input_big));
  rb_hash_aset(kw, ID2SYM(id_kw_output_endian), libbin_big_to_endian_sym(output_big));
  if (!NIL_P(parent)) rb_hash_aset(kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(kw, ID2SYM(id_kw_index), index);
  VALUE argv[3] = { input, output, kw };
  return rb_funcallv_kw(obj, id___set_convert_state, 3, argv, RB_PASS_KEYWORDS);
}

struct deep_state_args {
  VALUE self;
  libbin_ctx_t *ctx;
  cStructure_state_t *prev;
  uint32_t flags;
  uint8_t mode;
};

static VALUE deep_state_body(VALUE p) {
  struct deep_state_args *a = (struct deep_state_args *)p;
  if (a->mode == 0)
    cStructure_load_fields_ctx(a->self, a->ctx, a->flags, 0, LIBBIN_MAX_FRAMES);
  else if (a->mode == 1)
    cStructure_dump_fields_ctx(a->self, a->ctx, a->flags, 0, LIBBIN_MAX_FRAMES);
  else
    cStructure_convert_fields_ctx(a->self, a->ctx, a->flags, 0, LIBBIN_MAX_FRAMES);
  return a->self;
}

static VALUE deep_state_ensure(VALUE p) {
  struct deep_state_args *a = (struct deep_state_args *)p;
  libbin_unset_frame_state(a->self, a->mode, a->prev);
  return Qnil;
}

static VALUE cStructure_load_fast(VALUE self, libbin_ctx_t *ctx, VALUE input_big, VALUE parent, VALUE index, uint32_t flags) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass)
    flags = ~0u;
  if ((flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_LOAD_MASK) && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    VALUE fields = rb_attr_get(klass, id_fields);
    int ibig = RTEST(input_big);
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = libbin_ctx_push_frame(ctx, self, 0, fidx, cStructure_state_ptr(self));
    for (long i = 0; i < RARRAY_LEN(fields); i++) {
      VALUE field = rb_ary_entry(fields, i);
      if (depth < LIBBIN_MAX_FRAMES)
        ctx->frames[depth].field = field;
      struct cField_data *fd;
      TypedData_Get_Struct(field, struct cField_data, &cField_type, fd);
      VALUE val = libbin_leaf_value_load(fd, &ctx->in_io, ibig, fd->length);
      if (!NIL_P(fd->name))
        rb_ivar_set(self, fd->ivar, val);
    }
    libbin_ctx_pop_frame(ctx, depth);
    return self;
  }
  if (!(flags & (LIBBIN_OVR_SET_LOAD | LIBBIN_OVR_LOAD_FIELDS))) {
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = ctx->frame_depth;
    cStructure_state_t *prev = cStructure_state_ptr(self);
    VALUE pos_val = LL2NUM(libbin_io_tell(&ctx->in_io));
    int use_inline = (depth < LIBBIN_INLINE_STATES);
    cStructure_state_t *st = use_inline ? &ctx->inline_states[depth] : ALLOC(cStructure_state_t);
    cStructure_init_state(st, use_inline ? 0 : 1);
    st->__input = ctx->in_io.io;
    st->__input_big = input_big;
    st->__parent = parent;
    st->__index = index;
    st->__position = pos_val;
    st->__cur_position = pos_val;
    st->active_ctx = ctx;
    RTYPEDDATA_DATA(self) = st;
    if (depth < LIBBIN_MAX_FRAMES) {
      libbin_ctx_push_frame(ctx, self, 0, fidx, prev);
      cStructure_load_fields_ctx(self, ctx, flags, 0, depth);
      libbin_ctx_pop_frame(ctx, depth);
      libbin_unset_frame_state(self, 0, prev);
    } else {
      struct deep_state_args da = { self, ctx, prev, flags, 0 };
      rb_ensure(deep_state_body, (VALUE)&da, deep_state_ensure, (VALUE)&da);
    }
    return self;
  }
  libbin_ctx_sync_to_ruby(ctx);
  libbin_call_inst_load_kw(self, ctx->in_io.io, input_big, parent, index);
  libbin_ctx_sync_from_ruby(ctx);
  return self;
}

static VALUE cStructure_dump_fast(VALUE self, libbin_ctx_t *ctx, VALUE output_big, VALUE parent, VALUE index, uint32_t flags) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass)
    flags = ~0u;
  if ((flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_DUMP_MASK) && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    VALUE fields = rb_attr_get(klass, id_fields);
    int obig = RTEST(output_big);
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = libbin_ctx_push_frame(ctx, self, 1, fidx, cStructure_state_ptr(self));
    for (long i = 0; i < RARRAY_LEN(fields); i++) {
      VALUE field = rb_ary_entry(fields, i);
      if (depth < LIBBIN_MAX_FRAMES)
        ctx->frames[depth].field = field;
      struct cField_data *fd;
      TypedData_Get_Struct(field, struct cField_data, &cField_type, fd);
      VALUE val = NIL_P(fd->name) ? Qnil : rb_ivar_get(self, fd->ivar);
      libbin_leaf_value_dump(fd, val, &ctx->out_io, obig, fd->length);
    }
    libbin_ctx_pop_frame(ctx, depth);
    return self;
  }
  if (!(flags & (LIBBIN_OVR_SET_DUMP | LIBBIN_OVR_DUMP_FIELDS))) {
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = ctx->frame_depth;
    cStructure_state_t *prev = cStructure_state_ptr(self);
    VALUE pos_val = LL2NUM(libbin_io_tell(&ctx->out_io));
    int use_inline = (depth < LIBBIN_INLINE_STATES);
    cStructure_state_t *st = use_inline ? &ctx->inline_states[depth] : ALLOC(cStructure_state_t);
    cStructure_init_state(st, use_inline ? 0 : 1);
    st->__output = ctx->out_io.io;
    st->__output_big = output_big;
    st->__parent = parent;
    st->__index = index;
    st->__position = pos_val;
    st->__cur_position = pos_val;
    st->active_ctx = ctx;
    RTYPEDDATA_DATA(self) = st;
    if (depth < LIBBIN_MAX_FRAMES) {
      libbin_ctx_push_frame(ctx, self, 1, fidx, prev);
      cStructure_dump_fields_ctx(self, ctx, flags, 0, depth);
      libbin_ctx_pop_frame(ctx, depth);
      libbin_unset_frame_state(self, 1, prev);
    } else {
      struct deep_state_args da = { self, ctx, prev, flags, 1 };
      rb_ensure(deep_state_body, (VALUE)&da, deep_state_ensure, (VALUE)&da);
    }
    return self;
  }
  libbin_ctx_sync_to_ruby(ctx);
  libbin_call_inst_dump_kw(self, ctx->out_io.io, output_big, parent, index);
  libbin_ctx_sync_from_ruby(ctx);
  return self;
}

static VALUE cStructure_convert_fast(VALUE self, libbin_ctx_t *ctx, VALUE input_big, VALUE output_big, VALUE parent, VALUE index, uint32_t flags) {
  VALUE klass = rb_obj_class(self);
  if (CLASS_OF(self) != klass)
    flags = ~0u;
  if ((flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_CONVERT_MASK) && !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
    VALUE fields = rb_attr_get(klass, id_fields);
    int ibig = RTEST(input_big);
    int obig = RTEST(output_big);
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = libbin_ctx_push_frame(ctx, self, 2, fidx, cStructure_state_ptr(self));
    for (long i = 0; i < RARRAY_LEN(fields); i++) {
      VALUE field = rb_ary_entry(fields, i);
      if (depth < LIBBIN_MAX_FRAMES)
        ctx->frames[depth].field = field;
      struct cField_data *fd;
      TypedData_Get_Struct(field, struct cField_data, &cField_type, fd);
      VALUE val = libbin_leaf_value_convert(fd, &ctx->in_io, &ctx->out_io, ibig, obig, fd->length);
      if (!NIL_P(fd->name))
        rb_ivar_set(self, fd->ivar, val);
    }
    libbin_ctx_pop_frame(ctx, depth);
    return self;
  }
  if (!(flags & (LIBBIN_OVR_SET_CONVERT | LIBBIN_OVR_CONVERT_FIELDS))) {
    VALUE fidx = !NIL_P(index) ? index : ctx->pending_index;
    ctx->pending_index = Qnil;
    size_t depth = ctx->frame_depth;
    cStructure_state_t *prev = cStructure_state_ptr(self);
    VALUE pos_val = LL2NUM(libbin_io_tell(&ctx->in_io));
    int use_inline = (depth < LIBBIN_INLINE_STATES);
    cStructure_state_t *st = use_inline ? &ctx->inline_states[depth] : ALLOC(cStructure_state_t);
    cStructure_init_state(st, use_inline ? 0 : 1);
    st->__input = ctx->in_io.io;
    st->__output = ctx->out_io.io;
    st->__input_big = input_big;
    st->__output_big = output_big;
    st->__parent = parent;
    st->__index = index;
    st->__position = pos_val;
    st->__cur_position = pos_val;
    st->active_ctx = ctx;
    RTYPEDDATA_DATA(self) = st;
    if (depth < LIBBIN_MAX_FRAMES) {
      libbin_ctx_push_frame(ctx, self, 2, fidx, prev);
      cStructure_convert_fields_ctx(self, ctx, flags, 0, depth);
      libbin_ctx_pop_frame(ctx, depth);
      libbin_unset_frame_state(self, 2, prev);
    } else {
      struct deep_state_args da = { self, ctx, prev, flags, 2 };
      rb_ensure(deep_state_body, (VALUE)&da, deep_state_ensure, (VALUE)&da);
    }
    return self;
  }
  libbin_ctx_sync_to_ruby(ctx);
  libbin_call_inst_convert_kw(self, ctx->in_io.io, ctx->out_io.io, input_big, output_big, parent, index);
  libbin_ctx_sync_from_ruby(ctx);
  return self;
}

static VALUE cStructure_load_body(VALUE self) {
  return rb_funcall(self, id___load_fields, 0);
}

static VALUE cStructure_load_ensure(VALUE self) {
  return rb_funcall(self, id___unset_load_state, 0);
}

struct top_inst_args {
  VALUE self;
  libbin_ctx_t *ctx;
  VALUE input_big;
  VALUE output_big;
  VALUE parent;
  VALUE index;
  uint32_t flags;
  uint8_t mode;
};

static VALUE top_inst_body(VALUE args_p) {
  struct top_inst_args *a = (struct top_inst_args *)args_p;
  if (a->mode == 0)
    return cStructure_load_fast(a->self, a->ctx, a->input_big, a->parent, a->index, a->flags);
  else if (a->mode == 1)
    return cStructure_dump_fast(a->self, a->ctx, a->output_big, a->parent, a->index, a->flags);
  else
    return cStructure_convert_fast(a->self, a->ctx, a->input_big, a->output_big, a->parent, a->index, a->flags);
}

static VALUE top_inst_rescue_wrapper(VALUE args_p) {
  struct top_inst_args *a = (struct top_inst_args *)args_p;
  return rb_rescue(top_inst_body, args_p, libbin_ctx_rescue, (VALUE)a->ctx);
}

static VALUE cStructure_load(int argc, VALUE *argv, VALUE self) {
  VALUE input, endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "1:", &input, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[3];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
    }
    VALUE kw_vals[3] = { Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 3, kw_vals);
    if (kw_vals[0] != Qundef) endian = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
  }
  VALUE klass = rb_obj_class(self);
  VALUE input_big = libbin_resolve_big(klass, endian);
  uint32_t flags = (CLASS_OF(self) == klass) ? libbin_get_structure_flags(klass) : ~0u;
  if (!(flags & (LIBBIN_OVR_SET_LOAD | LIBBIN_OVR_LOAD_FIELDS))) {
    libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, Qnil, 0);
    if (pctx) {
      libbin_ctx_sync_from_ruby(pctx);
      cStructure_load_fast(self, pctx, input_big, parent, index, flags);
      libbin_ctx_sync_to_ruby(pctx);
      return self;
    }
    libbin_ctx_t ctx;
    libbin_ctx_init_load(&ctx, input);
    struct top_inst_args args = { self, &ctx, input_big, Qnil, parent, index, flags, 0 };
    rb_ensure(top_inst_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
    return self;
  }
  libbin_call_set_load_state_kw(self, input, input_big, parent, index);
  rb_ensure(cStructure_load_body, self, cStructure_load_ensure, self);
  return self;
}

static VALUE cStructure_dump_body(VALUE self) {
  return rb_funcall(self, id___dump_fields, 0);
}

static VALUE cStructure_dump_ensure(VALUE self) {
  return rb_funcall(self, id___unset_dump_state, 0);
}

static VALUE cStructure_dump(int argc, VALUE *argv, VALUE self) {
  VALUE output, endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "1:", &output, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[3];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_endian;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
    }
    VALUE kw_vals[3] = { Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 3, kw_vals);
    if (kw_vals[0] != Qundef) endian = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
  }
  VALUE klass = rb_obj_class(self);
  VALUE output_big = libbin_resolve_big(klass, endian);
  uint32_t flags = (CLASS_OF(self) == klass) ? libbin_get_structure_flags(klass) : ~0u;
  if (!(flags & (LIBBIN_OVR_SET_DUMP | LIBBIN_OVR_DUMP_FIELDS))) {
    libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
    if (pctx) {
      libbin_ctx_sync_from_ruby(pctx);
      cStructure_dump_fast(self, pctx, output_big, parent, index, flags);
      libbin_ctx_sync_to_ruby(pctx);
      return self;
    }
    libbin_ctx_t ctx;
    libbin_ctx_init_dump(&ctx, output);
    struct top_inst_args args = { self, &ctx, Qnil, output_big, parent, index, flags, 1 };
    rb_ensure(top_inst_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
    return self;
  }
  libbin_call_set_dump_state_kw(self, output, output_big, parent, index);
  rb_ensure(cStructure_dump_body, self, cStructure_dump_ensure, self);
  return self;
}

static VALUE cStructure_convert_body(VALUE self) {
  return rb_funcall(self, id___convert_fields, 0);
}

static VALUE cStructure_convert_ensure(VALUE self) {
  return rb_funcall(self, id___unset_convert_state, 0);
}

static VALUE cStructure_convert(int argc, VALUE *argv, VALUE self) {
  VALUE input, output, input_endian = Qnil, output_endian = Qnil, parent = Qnil, index = Qnil, opts = Qnil;
  rb_scan_args(argc, argv, "2:", &input, &output, &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[4];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_input_endian;
      kw_ids[1] = id_kw_output_endian;
      kw_ids[2] = id_kw_parent;
      kw_ids[3] = id_kw_index;
    }
    VALUE kw_vals[4] = { Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 4, kw_vals);
    if (kw_vals[0] != Qundef) input_endian = kw_vals[0];
    if (kw_vals[1] != Qundef) output_endian = kw_vals[1];
    if (kw_vals[2] != Qundef) parent = kw_vals[2];
    if (kw_vals[3] != Qundef) index = kw_vals[3];
  }
  VALUE klass = rb_obj_class(self);
  VALUE input_big = libbin_resolve_big(klass, input_endian);
  VALUE output_big = NIL_P(output_endian)
    ? (RTEST(input_big) ? Qfalse : Qtrue)
    : libbin_resolve_big(klass, output_endian);
  uint32_t flags = (CLASS_OF(self) == klass) ? libbin_get_structure_flags(klass) : ~0u;
  if (!(flags & (LIBBIN_OVR_SET_CONVERT | LIBBIN_OVR_CONVERT_FIELDS))) {
    libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, output, 2);
    if (pctx) {
      libbin_ctx_sync_from_ruby(pctx);
      cStructure_convert_fast(self, pctx, input_big, output_big, parent, index, flags);
      libbin_ctx_sync_to_ruby(pctx);
      return self;
    }
    libbin_ctx_t ctx;
    libbin_ctx_init_convert(&ctx, input, output);
    struct top_inst_args args = { self, &ctx, input_big, output_big, parent, index, flags, 2 };
    rb_ensure(top_inst_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
    return self;
  }
  libbin_call_set_convert_state_kw(self, input, output, input_big, output_big, parent, index);
  rb_ensure(cStructure_convert_body, self, cStructure_convert_ensure, self);
  return self;
}

struct shape_body_args {
  VALUE self;
  VALUE kind;
  long long stride_val;
};

static VALUE cStructure_shape_body(VALUE args_p) {
  struct shape_body_args *args = (struct shape_body_args *)args_p;
  VALUE members = rb_funcall(args->self, id___shape_fields, 1, args->kind);
  VALUE stride_expr = rb_attr_get(rb_obj_class(args->self), id_stride);
  if (RTEST(stride_expr))
    args->stride_val = NUM2LL(cStructure_decode_expression_ctx(args->self, NULL, stride_expr));
  return members;
}

static VALUE cStructure_shape_ensure(VALUE self) {
  return rb_funcall(self, id___unset_size_state, 0);
}

static VALUE cStructure_shape(int argc, VALUE *argv, VALUE self) {
  VALUE previous_offset = INT2FIX(0), parent = Qnil, index = Qnil, kind = cDataShape, opts = Qnil;
  rb_scan_args(argc, argv, "0:", &opts);
  if (!NIL_P(opts)) {
    static ID kw_ids[4];
    if (!kw_ids[0]) {
      kw_ids[0] = id_kw_previous_offset;
      kw_ids[1] = id_kw_parent;
      kw_ids[2] = id_kw_index;
      kw_ids[3] = id_kw_kind;
    }
    VALUE kw_vals[4] = { Qundef, Qundef, Qundef, Qundef };
    rb_get_kwargs(opts, kw_ids, 0, 4, kw_vals);
    if (kw_vals[0] != Qundef && !NIL_P(kw_vals[0])) previous_offset = kw_vals[0];
    if (kw_vals[1] != Qundef) parent = kw_vals[1];
    if (kw_vals[2] != Qundef) index = kw_vals[2];
    if (kw_vals[3] != Qundef && !NIL_P(kw_vals[3])) kind = kw_vals[3];
  }
  VALUE size_kw = rb_hash_new();
  rb_hash_aset(size_kw, ID2SYM(id_kw_previous_offset), previous_offset);
  if (!NIL_P(parent)) rb_hash_aset(size_kw, ID2SYM(id_kw_parent), parent);
  if (!NIL_P(index))  rb_hash_aset(size_kw, ID2SYM(id_kw_index), index);
  rb_funcallv_kw(self, id___set_size_state, 1, &size_kw, RB_PASS_KEYWORDS);
  struct shape_body_args body_args = { self, kind, 0 };
  VALUE members = rb_ensure(cStructure_shape_body, (VALUE)&body_args, cStructure_shape_ensure, self);
  long has_members = RARRAY_LEN(rb_funcall(rb_funcall(members, id_values, 0), id_compact, 0)) > 0;
  if (body_args.stride_val > 0) {
    ptrdiff_t prev_off = NUM2LL(previous_offset);
    VALUE target_end = LL2NUM(prev_off + (ptrdiff_t)body_args.stride_val - 1);
    if (!has_members) {
      VALUE empty_args[] = { previous_offset, target_end };
      return rb_class_new_instance(2, empty_args, kind);
    }
    VALUE shape = rb_class_new_instance(1, &members, kind);
    rb_funcall(shape, id___extend_range, 2, previous_offset, target_end);
    return shape;
  }
  if (!has_members)
    return Qnil;
  return rb_class_new_instance(1, &members, kind);
}

#define LIBBIN_LEAF_CACHE_MAX 64

static inline long libbin_extract_leaf_fields(
    VALUE fields,
    struct cField_data **fds,
    VALUE *field_objs,
    size_t *out_fixed_bytes)
{
  long nf = RARRAY_LEN(fields);
  if (nf > LIBBIN_LEAF_CACHE_MAX)
    return -1;
  size_t total = 0;
  int fixed = 1;
  for (long j = 0; j < nf; j++) {
    VALUE fobj = RARRAY_CONST_PTR(fields)[j];
    struct cField_data *fd;
    TypedData_Get_Struct(fobj, struct cField_data, &cField_type, fd);
    field_objs[j] = fobj;
    fds[j] = fd;
    if (fixed) {
      libbin_scalar_kind_t eff = fd->scalar_kind ? (libbin_scalar_kind_t)fd->scalar_kind : (libbin_scalar_kind_t)fd->leaf_scalar_kind;
      size_t esz = libbin_scalar_elem_size(eff);
      if (esz == 0) {
        fixed = 0;
      } else if (NIL_P(fd->length)) {
        if (eff == SCALAR_STR || eff == SCALAR_ZSTR || eff == SCALAR_SKIP)
          fixed = 0;
        else
          total += esz;
      } else if (fd->length == sym_eof) {
        fixed = 0;
      } else if (FIXNUM_P(fd->length) || RB_INTEGER_TYPE_P(fd->length)) {
        long flen = NUM2LONG(fd->length);
        if (flen < 0)
          fixed = 0;
        else
          total += esz * (size_t)flen;
      } else {
        fixed = 0;
      }
    }
  }
  *out_fixed_bytes = fixed ? total : 0;
  return nf;
}

static VALUE cStructure_singl_load_ctx(
    VALUE klass,
    libbin_ctx_t *ctx,
    VALUE input_big,
    VALUE parent,
    VALUE index,
    VALUE length,
    uint32_t flags)
{
  int fast_alloc = !(flags & LIBBIN_OVR_INIT);
  int fast_inst = !(flags & (LIBBIN_OVR_INST_LOAD | LIBBIN_OVR_SET_LOAD | LIBBIN_OVR_LOAD_FIELDS));
  VALUE res;
  if (length == sym_eof) {
    if (fast_alloc && fast_inst &&
        (flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_LOAD_MASK) &&
        !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      VALUE fields = rb_attr_get(klass, id_fields);
      struct cField_data *fds[LIBBIN_LEAF_CACHE_MAX];
      VALUE fobjs[LIBBIN_LEAF_CACHE_MAX];
      size_t elem_bytes = 0;
      long nf = libbin_extract_leaf_fields(fields, fds, fobjs, &elem_bytes);
      if (nf >= 0 && elem_bytes > 0) {
        size_t rem = 0;
        VALUE raw_guard = Qnil;
        libbin_io_t mem_io;
        libbin_io_t *src_io = &ctx->in_io;
        if (!libbin_io_remaining_bytes(src_io, &rem)) {
          raw_guard = libbin_io_read_to_eof(src_io);
          rem = (size_t)RSTRING_LEN(raw_guard);
          if (rem == 0)
            return rb_ary_new_capa(0);
          libbin_io_init(&mem_io, raw_guard, 0);
          src_io = &mem_io;
        }
        size_t tail = rem % elem_bytes;
        if (tail != 0)
          rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", tail, elem_bytes);
        long l = (long)(rem / elem_bytes);
        res = rb_ary_new_capa(l);
        int ibig = RTEST(input_big);
        size_t depth = libbin_ctx_push_frame(ctx, Qnil, 0, Qnil, NULL);
        for (long i = 0; i < l; i++) {
          VALUE obj = cStructure_alloc(klass);
          if (depth < LIBBIN_MAX_FRAMES) {
            ctx->frames[depth].self = obj;
            ctx->frames[depth].index = NIL_P(index) ? LONG2NUM(i) : index;
          }
          for (long j = 0; j < nf; j++) {
            if (depth < LIBBIN_MAX_FRAMES)
              ctx->frames[depth].field = fobjs[j];
            VALUE val = libbin_leaf_value_load(fds[j], src_io, ibig, fds[j]->length);
            if (!NIL_P(fds[j]->name))
              rb_ivar_set(obj, fds[j]->ivar, val);
          }
          rb_ary_push(res, obj);
        }
        RB_GC_GUARD(raw_guard);
        RB_GC_GUARD(fields);
        libbin_ctx_pop_frame(ctx, depth);
        return res;
      }
    }
    res = rb_ary_new();
    long i = 0;
    while (!libbin_io_eof(&ctx->in_io)) {
      ptrdiff_t before_pos = libbin_io_tell(&ctx->in_io);
      VALUE obj = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      VALUE elem_idx = NIL_P(index) ? LONG2NUM(i) : index;
      if (fast_inst) {
        ctx->pending_index = elem_idx;
        cStructure_load_fast(obj, ctx, input_big, parent, index, flags);
      } else {
        libbin_ctx_sync_to_ruby(ctx);
        libbin_call_inst_load_kw(obj, ctx->in_io.io, input_big, parent, index);
        libbin_ctx_sync_from_ruby(ctx);
      }
      rb_ary_push(res, obj);
      ptrdiff_t after_pos = libbin_io_tell(&ctx->in_io);
      if (after_pos <= before_pos)
        rb_raise(eLibBinError, "length: :eof iteration did not advance input stream");
      i++;
    }
    ctx->pending_index = Qnil;
    return res;
  }
  if (!NIL_P(length)) {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    res = rb_ary_new_capa(l);
    if (fast_alloc && fast_inst && l > 0 &&
        (flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_LOAD_MASK) &&
        !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      VALUE fields = rb_attr_get(klass, id_fields);
      struct cField_data *fds[LIBBIN_LEAF_CACHE_MAX];
      VALUE fobjs[LIBBIN_LEAF_CACHE_MAX];
      size_t elem_bytes = 0;
      long nf = libbin_extract_leaf_fields(fields, fds, fobjs, &elem_bytes);
      if (nf >= 0) {
        int ibig = RTEST(input_big);
        size_t depth = libbin_ctx_push_frame(ctx, Qnil, 0, Qnil, NULL);
        for (long i = 0; i < l; i++) {
          VALUE obj = cStructure_alloc(klass);
          if (depth < LIBBIN_MAX_FRAMES) {
            ctx->frames[depth].self = obj;
            ctx->frames[depth].index = NIL_P(index) ? LONG2NUM(i) : index;
          }
          for (long j = 0; j < nf; j++) {
            if (depth < LIBBIN_MAX_FRAMES)
              ctx->frames[depth].field = fobjs[j];
            VALUE val = libbin_leaf_value_load(fds[j], &ctx->in_io, ibig, fds[j]->length);
            if (!NIL_P(fds[j]->name))
              rb_ivar_set(obj, fds[j]->ivar, val);
          }
          rb_ary_push(res, obj);
        }
        RB_GC_GUARD(fields);
        libbin_ctx_pop_frame(ctx, depth);
        return res;
      }
    }
    if (fast_alloc && fast_inst) {
      for (long i = 0; i < l; i++) {
        VALUE obj = cStructure_alloc(klass);
        ctx->pending_index = NIL_P(index) ? LONG2NUM(i) : index;
        cStructure_load_fast(obj, ctx, input_big, parent, index, flags);
        rb_ary_push(res, obj);
      }
      ctx->pending_index = Qnil;
    } else if (fast_inst) {
      for (long i = 0; i < l; i++) {
        VALUE obj = rb_class_new_instance(0, NULL, klass);
        ctx->pending_index = NIL_P(index) ? LONG2NUM(i) : index;
        cStructure_load_fast(obj, ctx, input_big, parent, index, flags);
        rb_ary_push(res, obj);
      }
      ctx->pending_index = Qnil;
    } else {
      for (long i = 0; i < l; i++) {
        VALUE obj = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
        libbin_ctx_sync_to_ruby(ctx);
        libbin_call_inst_load_kw(obj, ctx->in_io.io, input_big, parent, index);
        libbin_ctx_sync_from_ruby(ctx);
        rb_ary_push(res, obj);
      }
    }
    return res;
  } else {
    res = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
    if (fast_inst) {
      cStructure_load_fast(res, ctx, input_big, parent, index, flags);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      libbin_call_inst_load_kw(res, ctx->in_io.io, input_big, parent, index);
      libbin_ctx_sync_from_ruby(ctx);
    }
    return res;
  }
}

static VALUE cStructure_singl_dump_ctx(
    VALUE klass,
    VALUE value,
    libbin_ctx_t *ctx,
    VALUE output_big,
    VALUE parent,
    VALUE index,
    VALUE length,
    uint32_t flags)
{
  (void)klass;
  int fast_inst = !(flags & (LIBBIN_OVR_INST_DUMP | LIBBIN_OVR_SET_DUMP | LIBBIN_OVR_DUMP_FIELDS));
  if (!NIL_P(length)) {
    Check_Type(value, T_ARRAY);
    long l;
    if (length == sym_eof) {
      l = RARRAY_LEN(value);
    } else {
      l = NUM2LONG(length);
      if (l < 0)
        rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
      if (RARRAY_LEN(value) < l)
        rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", RARRAY_LEN(value), l);
    }
    if (fast_inst && l > 0 &&
        (flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_DUMP_MASK) &&
        !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      VALUE fields = rb_attr_get(klass, id_fields);
      struct cField_data *fds[LIBBIN_LEAF_CACHE_MAX];
      VALUE fobjs[LIBBIN_LEAF_CACHE_MAX];
      size_t elem_bytes = 0;
      long nf = libbin_extract_leaf_fields(fields, fds, fobjs, &elem_bytes);
      if (nf >= 0) {
        if (elem_bytes > 0)
          libbin_io_reserve_output(&ctx->out_io, (size_t)l * elem_bytes);
        int obig = RTEST(output_big);
        size_t depth = libbin_ctx_push_frame(ctx, Qnil, 1, Qnil, NULL);
        for (long i = 0; i < l; i++) {
          VALUE elem = rb_ary_entry(value, i);
          VALUE fidx = NIL_P(index) ? LONG2NUM(i) : index;
          if (RB_LIKELY(rb_obj_class(elem) == klass && CLASS_OF(elem) == klass)) {
            if (depth < LIBBIN_MAX_FRAMES) {
              ctx->frames[depth].self = elem;
              ctx->frames[depth].index = fidx;
            }
            for (long j = 0; j < nf; j++) {
              if (depth < LIBBIN_MAX_FRAMES)
                ctx->frames[depth].field = fobjs[j];
              VALUE val = NIL_P(fds[j]->name) ? Qnil : rb_ivar_get(elem, fds[j]->ivar);
              libbin_leaf_value_dump(fds[j], val, &ctx->out_io, obig, fds[j]->length);
            }
          } else {
            libbin_ctx_sync_to_ruby(ctx);
            libbin_call_inst_dump_kw(elem, ctx->out_io.io, output_big, parent, index);
            libbin_ctx_sync_from_ruby(ctx);
          }
        }
        RB_GC_GUARD(fields);
        libbin_ctx_pop_frame(ctx, depth);
        return value;
      }
    }
    if (fast_inst) {
      for (long i = 0; i < l; i++) {
        VALUE elem = rb_ary_entry(value, i);
        if (rb_obj_class(elem) == klass) {
          ctx->pending_index = NIL_P(index) ? LONG2NUM(i) : index;
          cStructure_dump_fast(elem, ctx, output_big, parent, index, flags);
        } else {
          libbin_ctx_sync_to_ruby(ctx);
          libbin_call_inst_dump_kw(elem, ctx->out_io.io, output_big, parent, index);
          libbin_ctx_sync_from_ruby(ctx);
        }
      }
      ctx->pending_index = Qnil;
    } else {
      for (long i = 0; i < l; i++) {
        libbin_ctx_sync_to_ruby(ctx);
        libbin_call_inst_dump_kw(rb_ary_entry(value, i), ctx->out_io.io, output_big, parent, index);
        libbin_ctx_sync_from_ruby(ctx);
      }
    }
  } else {
    if (fast_inst && rb_obj_class(value) == klass) {
      cStructure_dump_fast(value, ctx, output_big, parent, index, flags);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      libbin_call_inst_dump_kw(value, ctx->out_io.io, output_big, parent, index);
      libbin_ctx_sync_from_ruby(ctx);
    }
  }
  return value;
}

static VALUE cStructure_singl_convert_ctx(
    VALUE klass,
    libbin_ctx_t *ctx,
    VALUE input_big,
    VALUE output_big,
    VALUE parent,
    VALUE index,
    VALUE length,
    uint32_t flags)
{
  int fast_alloc = !(flags & LIBBIN_OVR_INIT);
  int fast_inst = !(flags & (LIBBIN_OVR_INST_CONVERT | LIBBIN_OVR_SET_CONVERT | LIBBIN_OVR_CONVERT_FIELDS));
  VALUE res;
  if (length == sym_eof) {
    if (fast_alloc && fast_inst &&
        (flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_CONVERT_MASK) &&
        !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      VALUE fields = rb_attr_get(klass, id_fields);
      struct cField_data *fds[LIBBIN_LEAF_CACHE_MAX];
      VALUE fobjs[LIBBIN_LEAF_CACHE_MAX];
      size_t elem_bytes = 0;
      long nf = libbin_extract_leaf_fields(fields, fds, fobjs, &elem_bytes);
      if (nf >= 0 && elem_bytes > 0) {
        size_t rem = 0;
        VALUE raw_guard = Qnil;
        libbin_io_t mem_io;
        libbin_io_t *src_io = &ctx->in_io;
        if (!libbin_io_remaining_bytes(src_io, &rem)) {
          raw_guard = libbin_io_read_to_eof(src_io);
          rem = (size_t)RSTRING_LEN(raw_guard);
          if (rem == 0)
            return rb_ary_new_capa(0);
          libbin_io_init(&mem_io, raw_guard, 0);
          src_io = &mem_io;
        }
        size_t tail = rem % elem_bytes;
        if (tail != 0)
          rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", tail, elem_bytes);
        long l = (long)(rem / elem_bytes);
        res = rb_ary_new_capa(l);
        if (l > 0)
          libbin_io_reserve_output(&ctx->out_io, (size_t)l * elem_bytes);
        int ibig = RTEST(input_big);
        int obig = RTEST(output_big);
        size_t depth = libbin_ctx_push_frame(ctx, Qnil, 2, Qnil, NULL);
        for (long i = 0; i < l; i++) {
          VALUE obj = cStructure_alloc(klass);
          if (depth < LIBBIN_MAX_FRAMES) {
            ctx->frames[depth].self = obj;
            ctx->frames[depth].index = NIL_P(index) ? LONG2NUM(i) : index;
          }
          for (long j = 0; j < nf; j++) {
            if (depth < LIBBIN_MAX_FRAMES)
              ctx->frames[depth].field = fobjs[j];
            VALUE val = libbin_leaf_value_convert(fds[j], src_io, &ctx->out_io, ibig, obig, fds[j]->length);
            if (!NIL_P(fds[j]->name))
              rb_ivar_set(obj, fds[j]->ivar, val);
          }
          rb_ary_push(res, obj);
        }
        RB_GC_GUARD(raw_guard);
        RB_GC_GUARD(fields);
        libbin_ctx_pop_frame(ctx, depth);
        return res;
      }
    }
    res = rb_ary_new();
    long i = 0;
    while (!libbin_io_eof(&ctx->in_io)) {
      ptrdiff_t before_pos = libbin_io_tell(&ctx->in_io);
      VALUE obj = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
      VALUE elem_idx = NIL_P(index) ? LONG2NUM(i) : index;
      if (fast_inst) {
        ctx->pending_index = elem_idx;
        cStructure_convert_fast(obj, ctx, input_big, output_big, parent, index, flags);
      } else {
        libbin_ctx_sync_to_ruby(ctx);
        libbin_call_inst_convert_kw(obj, ctx->in_io.io, ctx->out_io.io, input_big, output_big, parent, index);
        libbin_ctx_sync_from_ruby(ctx);
      }
      rb_ary_push(res, obj);
      ptrdiff_t after_pos = libbin_io_tell(&ctx->in_io);
      if (after_pos <= before_pos)
        rb_raise(eLibBinError, "length: :eof iteration did not advance input stream");
      i++;
    }
    ctx->pending_index = Qnil;
    return res;
  }
  if (!NIL_P(length)) {
    long l = NUM2LONG(length);
    if (l < 0)
      rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
    res = rb_ary_new_capa(l);
    if (fast_alloc && fast_inst && l > 0 &&
        (flags & LIBBIN_ALL_SCALAR_LEAF) && !(flags & LIBBIN_FAST_CONVERT_MASK) &&
        !LIBBIN_ATOMIC_LOAD(&libbin_scalar_overridden)) {
      VALUE fields = rb_attr_get(klass, id_fields);
      struct cField_data *fds[LIBBIN_LEAF_CACHE_MAX];
      VALUE fobjs[LIBBIN_LEAF_CACHE_MAX];
      size_t elem_bytes = 0;
      long nf = libbin_extract_leaf_fields(fields, fds, fobjs, &elem_bytes);
      if (nf >= 0) {
        if (elem_bytes > 0)
          libbin_io_reserve_output(&ctx->out_io, (size_t)l * elem_bytes);
        int ibig = RTEST(input_big);
        int obig = RTEST(output_big);
        size_t depth = libbin_ctx_push_frame(ctx, Qnil, 2, Qnil, NULL);
        for (long i = 0; i < l; i++) {
          VALUE obj = cStructure_alloc(klass);
          if (depth < LIBBIN_MAX_FRAMES) {
            ctx->frames[depth].self = obj;
            ctx->frames[depth].index = NIL_P(index) ? LONG2NUM(i) : index;
          }
          for (long j = 0; j < nf; j++) {
            if (depth < LIBBIN_MAX_FRAMES)
              ctx->frames[depth].field = fobjs[j];
            VALUE val = libbin_leaf_value_convert(fds[j], &ctx->in_io, &ctx->out_io, ibig, obig, fds[j]->length);
            if (!NIL_P(fds[j]->name))
              rb_ivar_set(obj, fds[j]->ivar, val);
          }
          rb_ary_push(res, obj);
        }
        RB_GC_GUARD(fields);
        libbin_ctx_pop_frame(ctx, depth);
        return res;
      }
    }
    if (fast_alloc && fast_inst) {
      for (long i = 0; i < l; i++) {
        VALUE obj = cStructure_alloc(klass);
        ctx->pending_index = NIL_P(index) ? LONG2NUM(i) : index;
        cStructure_convert_fast(obj, ctx, input_big, output_big, parent, index, flags);
        rb_ary_push(res, obj);
      }
      ctx->pending_index = Qnil;
    } else if (fast_inst) {
      for (long i = 0; i < l; i++) {
        VALUE obj = rb_class_new_instance(0, NULL, klass);
        ctx->pending_index = NIL_P(index) ? LONG2NUM(i) : index;
        cStructure_convert_fast(obj, ctx, input_big, output_big, parent, index, flags);
        rb_ary_push(res, obj);
      }
      ctx->pending_index = Qnil;
    } else {
      for (long i = 0; i < l; i++) {
        VALUE obj = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
        libbin_ctx_sync_to_ruby(ctx);
        libbin_call_inst_convert_kw(obj, ctx->in_io.io, ctx->out_io.io, input_big, output_big, parent, index);
        libbin_ctx_sync_from_ruby(ctx);
        rb_ary_push(res, obj);
      }
    }
    return res;
  } else {
    res = fast_alloc ? cStructure_alloc(klass) : rb_class_new_instance(0, NULL, klass);
    if (fast_inst) {
      cStructure_convert_fast(res, ctx, input_big, output_big, parent, index, flags);
    } else {
      libbin_ctx_sync_to_ruby(ctx);
      libbin_call_inst_convert_kw(res, ctx->in_io.io, ctx->out_io.io, input_big, output_big, parent, index);
      libbin_ctx_sync_from_ruby(ctx);
    }
    return res;
  }
}

struct top_singl_args {
  VALUE klass;
  VALUE value;
  libbin_ctx_t *ctx;
  VALUE input_big;
  VALUE output_big;
  VALUE parent;
  VALUE index;
  VALUE length;
  VALUE offset;
  VALUE limit;
  uint32_t flags;
  uint8_t mode;
};

struct pctx_load_limit_args {
  VALUE klass;
  libbin_ctx_t *pctx;
  VALUE input_big;
  VALUE parent;
  VALUE index;
  VALUE length;
  ptrdiff_t prev_limit;
  uint32_t flags;
};

static VALUE pctx_load_limit_body(VALUE p) {
  struct pctx_load_limit_args *a = (struct pctx_load_limit_args *)p;
  return cStructure_singl_load_ctx(a->klass, a->pctx, a->input_big, a->parent, a->index, a->length, a->flags);
}

static VALUE pctx_load_limit_ensure(VALUE p) {
  struct pctx_load_limit_args *a = (struct pctx_load_limit_args *)p;
  a->pctx->in_io.end_limit = a->prev_limit;
  return Qnil;
}

void libbin_apply_in_offset_limit(libbin_io_t *io, VALUE off_val, VALUE lim_val) {
  if (!NIL_P(off_val)) {
    ptrdiff_t off = (ptrdiff_t)NUM2LL(off_val);
    if (off < 0)
      rb_raise(rb_eArgError, "offset must be non-negative: %td", off);
    libbin_io_seek(io, off);
  }
  if (!NIL_P(lim_val)) {
    ptrdiff_t lim = (ptrdiff_t)NUM2LL(lim_val);
    if (lim < 0)
      rb_raise(rb_eArgError, "limit must be non-negative: %td", lim);
    ptrdiff_t start = libbin_io_tell(io);
    ptrdiff_t new_lim = start + lim;
    if (io->end_limit >= 0 && new_lim > io->end_limit)
      new_lim = io->end_limit;
    io->end_limit = new_lim;
  }
}

static VALUE top_singl_body(VALUE args_p) {
  struct top_singl_args *a = (struct top_singl_args *)args_p;
  if (a->mode == 0) {
    libbin_apply_in_offset_limit(&a->ctx->in_io, a->offset, a->limit);
    return cStructure_singl_load_ctx(a->klass, a->ctx, a->input_big, a->parent, a->index, a->length, a->flags);
  } else if (a->mode == 1)
    return cStructure_singl_dump_ctx(a->klass, a->value, a->ctx, a->output_big, a->parent, a->index, a->length, a->flags);
  else
    return cStructure_singl_convert_ctx(a->klass, a->ctx, a->input_big, a->output_big, a->parent, a->index, a->length, a->flags);
}

static VALUE top_singl_rescue_wrapper(VALUE args_p) {
  struct top_singl_args *a = (struct top_singl_args *)args_p;
  return rb_rescue(top_singl_body, args_p, libbin_ctx_rescue, (VALUE)a->ctx);
}

static VALUE cStructure_singl_load(int argc, VALUE *argv, VALUE self) {
  VALUE input, endian, length, off_val, lim_val, parent, index;
  libbin_extract_load_kwargs(argc, argv, &input, &endian, &length, &off_val, &lim_val, &parent, &index);
  VALUE input_big = libbin_resolve_big(self, endian);
  uint32_t flags = libbin_get_structure_flags(self);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, Qnil, 0);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    VALUE res;
    if (!NIL_P(off_val) || !NIL_P(lim_val)) {
      ptrdiff_t prev_limit = pctx->in_io.end_limit;
      libbin_apply_in_offset_limit(&pctx->in_io, off_val, lim_val);
      struct pctx_load_limit_args la = { self, pctx, input_big, parent, index, length, prev_limit, flags };
      res = rb_ensure(pctx_load_limit_body, (VALUE)&la, pctx_load_limit_ensure, (VALUE)&la);
    } else {
      res = cStructure_singl_load_ctx(self, pctx, input_big, parent, index, length, flags);
    }
    libbin_ctx_sync_to_ruby(pctx);
    return res;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_load(&ctx, input);
  struct top_singl_args args = { self, Qnil, &ctx, input_big, Qnil, parent, index, length, off_val, lim_val, flags, 0 };
  return rb_ensure(top_singl_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
}

static VALUE cStructure_singl_dump(int argc, VALUE *argv, VALUE self) {
  VALUE value, output, endian, length, parent, index;
  libbin_extract_dump_kwargs(argc, argv, &value, &output, &endian, &length, &parent, &index);
  VALUE output_big = libbin_resolve_big(self, endian);
  uint32_t flags = libbin_get_structure_flags(self);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, Qnil, output, 1);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    VALUE res = cStructure_singl_dump_ctx(self, value, pctx, output_big, parent, index, length, flags);
    libbin_ctx_sync_to_ruby(pctx);
    return res;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_dump(&ctx, output);
  struct top_singl_args args = { self, value, &ctx, Qnil, output_big, parent, index, length, Qnil, Qnil, flags, 1 };
  return rb_ensure(top_singl_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
}

static VALUE cStructure_singl_convert(int argc, VALUE *argv, VALUE self) {
  VALUE input, output, input_endian, output_endian, length, parent, index;
  libbin_extract_convert_kwargs(argc, argv, &input, &output, &input_endian, &output_endian, &length, &parent, &index);
  VALUE input_big = libbin_resolve_big(self, input_endian);
  VALUE output_big = NIL_P(output_endian)
    ? (RTEST(input_big) ? Qfalse : Qtrue)
    : libbin_resolve_big(self, output_endian);
  uint32_t flags = libbin_get_structure_flags(self);
  libbin_ctx_t *pctx = libbin_ctx_from_parent(parent, input, output, 2);
  if (pctx) {
    libbin_ctx_sync_from_ruby(pctx);
    VALUE res = cStructure_singl_convert_ctx(self, pctx, input_big, output_big, parent, index, length, flags);
    libbin_ctx_sync_to_ruby(pctx);
    return res;
  }
  libbin_ctx_t ctx;
  libbin_ctx_init_convert(&ctx, input, output);
  struct top_singl_args args = { self, Qnil, &ctx, input_big, output_big, parent, index, length, Qnil, Qnil, flags, 2 };
  return rb_ensure(top_singl_rescue_wrapper, (VALUE)&args, libbin_ctx_ensure, (VALUE)&ctx);
}

static VALUE cStructure_singl_shape(int argc, VALUE *argv, VALUE self) {
  VALUE value, previous_offset, kind, length, parent, index;
  libbin_extract_shape_kwargs(argc, argv, &value, &previous_offset, &kind, &length, &parent, &index);
  VALUE res;
  if (!NIL_P(length)) {
    long l;
    if (length == sym_eof) {
      Check_Type(value, T_ARRAY);
      l = RARRAY_LEN(value);
    } else {
      l = NUM2LONG(length);
      if (l < 0)
        rb_raise(rb_eArgError, "length must be non-negative: %ld", l);
      if (NIL_P(value)) {
        value = rb_ary_new_capa(l);
        for (long i = 0; i < l; i++)
          rb_ary_push(value, rb_class_new_instance(0, NULL, self));
      } else {
        Check_Type(value, T_ARRAY);
        if (RARRAY_LEN(value) < l)
          rb_raise(rb_eArgError, "array too short for length: got %ld needed %ld", RARRAY_LEN(value), l);
      }
    }
    VALUE cur_offset = previous_offset;
    res = rb_ary_new_capa(l);
    for (long i = 0; i < l; i++) {
      VALUE sh = libbin_call_inst_shape_kw(rb_ary_entry(value, i), cur_offset, parent, index, kind);
      rb_ary_store(res, i, sh);
      if (!NIL_P(sh)) {
        VALUE last = rb_funcall(sh, id_last, 0);
        if (RTEST(last)) {
          ptrdiff_t pos = NUM2LL(last);
          if (pos >= 0)
            cur_offset = LL2NUM(pos + 1);
        }
      }
    }
    res = rb_class_new_instance(1, &res, kind);
  } else {
    if (NIL_P(value))
      value = rb_class_new_instance(0, NULL, self);
    res = libbin_call_inst_shape_kw(value, previous_offset, parent, index, kind);
  }
  return res;
}

static void define_cStructure(void) {
  id_fields = rb_intern("@fields");
  id_instance_exec = rb_intern("instance_exec");
  id_last = rb_intern("last");
  id_values = rb_intern("values");
  id_compact = rb_intern("compact");
  id_output = rb_intern("output");
  id_print = rb_intern("print");
  id_unpack = rb_intern("unpack");
  id_pack = rb_intern("pack");
  id_first = rb_intern("first");
  id_initialize = rb_intern("initialize");
  id_instance_method = rb_intern("instance_method");
  id_method = rb_intern("method");
  id_owner = rb_intern("owner");
  id_source_location = rb_intern("source_location");
  id___libbin_flags = rb_intern("@__libbin_flags");
  id___libbin_flags_gen = rb_intern("@__libbin_flags_gen");
  id_stride = rb_intern("@stride");
  id___extend_range = rb_intern("__extend_range");
  id___endian = rb_intern("@__endian");
  id_kw_offset = rb_intern("offset");
  id_kw_limit = rb_intern("limit");
  id_Enum = rb_intern("Enum");
  id_Bitfield = rb_intern("Bitfield");
  id_decode = rb_intern("decode");
  id_encode = rb_intern("encode");
  id___set_value = rb_intern("__set_value");
  id___get_value = rb_intern("__get_value");
  id_ivar_type = rb_intern("@type");
  id_ivar_map_to = rb_intern("@map_to");
  id_ivar_map_from = rb_intern("@map_from");
  id_ivar_compiled_fast = rb_intern("@compiled_fast");
  id_ivar_custom_initialize = rb_intern("@custom_initialize");

  id___set_load_state = rb_intern("__set_load_state");
  id___unset_load_state = rb_intern("__unset_load_state");
  id___load_field = rb_intern("__load_field");
  id___load_fields = rb_intern("__load_fields");
  id_load = rb_intern("load");
  id___load = rb_intern("__load");

  id___set_dump_state = rb_intern("__set_dump_state");
  id___unset_dump_state = rb_intern("__unset_dump_state");
  id___dump_field = rb_intern("__dump_field");
  id___dump_fields = rb_intern("__dump_fields");
  id_dump = rb_intern("dump");
  id___dump = rb_intern("__dump");

  id___set_convert_state = rb_intern("__set_convert_state");
  id___unset_convert_state = rb_intern("__unset_convert_state");
  id___convert_field = rb_intern("__convert_field");
  id___convert_fields = rb_intern("__convert_fields");
  id_convert = rb_intern("convert");
  id___convert = rb_intern("__convert");

  id___set_size_state = rb_intern("__set_size_state");
  id___unset_size_state = rb_intern("__unset_size_state");
  id___shape_field = rb_intern("__shape_field");
  id___shape_fields = rb_intern("__shape_fields");
  id_shape = rb_intern("shape");
  id___shape = rb_intern("__shape");

  cStructure = rb_define_class_under(mLibBin, "Structure", rb_cObject);
  cStructure_sclass = rb_singleton_class(cStructure);
  rb_gc_register_mark_object(cStructure_sclass);
#ifdef HAVE_RB_RACTOR_LOCAL_STORAGE_VALUE_NEWKEY
  libbin_ractor_flags_key = rb_ractor_local_storage_value_newkey();
#endif
  rb_define_alloc_func(cStructure, cStructure_alloc);
  rb_define_singleton_method(cStructure, "method_added", cStructure_method_added, 1);
  rb_define_singleton_method(cStructure, "singleton_method_added", cStructure_singleton_method_added, 1);
  rb_define_singleton_method(cStructure, "__bump_override_gen", cStructure_bump_override_gen, 0);
  rb_define_singleton_method(cStructure, "__set_data_types_file", cStructure_set_data_types_file, 1);
  rb_define_singleton_method(cStructure, "__preprocess_expression", cStructure_preprocess_expression, 1);
  /**
   * Create new Structure object.
   * @return [Structure] a new Structure instance with state set to nil.
   */
  rb_define_method(cStructure, "initialize", cStructure_initialize, 0);

  DEFINE_STRUCT_STATE_ACCESSORS(parent);
  DEFINE_STRUCT_STATE_ACCESSORS(index);
  DEFINE_STRUCT_STATE_ACCESSORS(position);
  DEFINE_STRUCT_STATE_ACCESSORS(cur_position);
  DEFINE_STRUCT_STATE_ACCESSORS(input);
  DEFINE_STRUCT_STATE_ACCESSORS(output);
  rb_define_method(cStructure, "__input_endian", cStructure_get_input_endian, 0);
  rb_define_method(cStructure, "__input_endian=", cStructure_set_input_endian, 1);
  rb_define_method(cStructure, "__output_endian", cStructure_get_output_endian, 0);
  rb_define_method(cStructure, "__output_endian=", cStructure_set_output_endian, 1);

  DEFINE_STRUCT_STATE_ACCESSORS(offset);
  DEFINE_STRUCT_STATE_ACCESSORS(condition);
  DEFINE_STRUCT_STATE_ACCESSORS(type);
  DEFINE_STRUCT_STATE_ACCESSORS(length);
  DEFINE_STRUCT_STATE_ACCESSORS(iterator);
  DEFINE_STRUCT_STATE_ACCESSORS(count);
  DEFINE_STRUCT_STATE_ACCESSORS(value);

  /**
   * @overload __set_convert_state(input, output, input_endian: nil, output_endian: nil, parent: nil, index: nil)
   *   Set attributes for conversion
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to read data from
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to write data to
   *   @param input_endian [:little, :big, nil] endianness of +input+
   *   @param output_endian [:little, :big, nil] endianness of +output+ (defaults to opposite of +input_endian+)
   *   @param parent [nil,Structure] the parent if it exists, nil otherwise
   *   @param index [nil,Integer] the index if the structure is repeated, nil otherwise
   *   @return [nil]
   *   @example
   *     # Original Ruby implementation
   *     def __set_convert_state(input, output, input_endian: nil, output_endian: nil, parent: nil, index: nil)
   *       __input_endian = input_endian || self.class.endian || LibBin.default_endian
   *       __output_endian = output_endian || (__input_endian == :big ? :little : :big)
   *       __input = input
   *       __output = output
   *       __parent = parent
   *       __index = index
   *       __position = input.tell
   *       __cur_position = __position
   *     end
   */
  rb_define_method(cStructure, "__set_convert_state", cStructure_set_convert_state, -1);
  /**
   * Unset attributes after conversion.
   * @return [nil]
   * @example
   *   # Original Ruby implementation
   *   def __unset_convert_state
   *     __input_endian = nil
   *     __output_endian = nil
   *     __input = nil
   *     __output = nil
   *     __parent = nil
   *     __index = nil
   *     __position = nil
   *     __cur_position = nil
   *   end
   */
  rb_define_method(cStructure, "__unset_convert_state", cStructure_unset_convert_state, 0);
  /**
   * @overload __set_size_state(previous_offset: 0, parent: nil, index: nil)
   *   Set attributes for computing size or shape
   *   @param previous_offset [Integer] The base position of the field
   *   @param parent [nil,Structure] the parent if it exists, nil otherwise
   *   @param index [nil,Integer] the index if the structure is repeated, nil otherwise
   *   @return [nil]
   *   @example
   *     # Original Ruby implementation
   *     def __set_size_state(previous_offset: 0, parent: nil, index: nil)
   *       __parent = parent
   *       __index = index
   *       __position = previous_offset
   *       __cur_position = __position
   *     end
   */
  rb_define_method(cStructure, "__set_size_state", cStructure_set_size_state, -1);
  /**
   * Unset attributes after size or shape computation
   * @return [nil]
   * @example
   *   # Orignal Ruby implementation
   *   def __unset_size_state
   *     __parent = nil
   *     __index = nil
   *     __position = nil
   *     __cur_position = nil
   *   end
   */
  rb_define_method(cStructure, "__unset_size_state", cStructure_unset_size_state, 0);
  /**
   * @overload __set_load_state(input, endian: nil, parent: nil, index: nil)
   *   Set attributes for loading
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to read data from
   *   @param endian [:little, :big, nil] endianness of +input+
   *   @param parent [nil,Structure] the parent if it exists, nil otherwise
   *   @param index [nil,Integer] the index if the structure is repeated, nil otherwise
   *   @return [nil]
   *   @example
   *     # Original Ruby implementation
   *     def __set_load_state(input, endian: nil, parent: nil, index: nil)
   *       __input_endian = endian || self.class.endian || LibBin.default_endian
   *       __input = input
   *       __parent = parent
   *       __index = index
   *       __position = input.tell
   *       __cur_position = __position
   *     end
   */
  rb_define_method(cStructure, "__set_load_state", cStructure_set_load_state, -1);
  /**
   * Unset attributes after loading
   * @return [nil]
   * @example
   *   # Original Ruby implementation
   *   def __unset_load_state
   *     __input_endian = nil
   *     __input = nil
   *     __parent = nil
   *     __index = nil
   *     __position = nil
   *     __cur_position = nil
   *   end
   */
  rb_define_method(cStructure, "__unset_load_state", cStructure_unset_load_state, 0);
  /**
   * @overload __set_dump_state(output, endian: nil, parent: nil, index: nil)
   *   Set attributes for dumping
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to write data to
   *   @param endian [:little, :big, nil] endianness of +output+
   *   @param parent [nil,Structure] the parent if it exists, nil otherwise
   *   @param index [nil,Integer] the index if the structure is repeated, nil otherwise
   *   @return [nil]
   *   @example
   *     # Original Ruby implementation
   *     def __set_dump_state(output, endian: nil, parent: nil, index: nil)
   *       __output_endian = endian || self.class.endian || LibBin.default_endian
   *       __output = output
   *       __parent = parent
   *       __index = index
   *       __position = output.tell
   *       __cur_position = __position
   *     end
   */
  rb_define_method(cStructure, "__set_dump_state", cStructure_set_dump_state, -1);
  /**
   * Unset attributes after dumping
   * @return [nil]
   * @example
   *   # Original Ruby implementation
   *   def __unset_dump_state
   *     __output_endian = nil
   *     __output = nil
   *     __parent = nil
   *     __index = nil
   *     __position = nil
   *     __cur_position = nil
   *   end
   */
  rb_define_method(cStructure, "__unset_dump_state", cStructure_unset_dump_state, 0);

  /**
   * @overload __decode_expression(expression)
   *   Decode the given expression in the context of the receiver.
   *   @param expression [Proc,Object] the expression to decode
   *   @return [Object] the decoded value
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_expression(expression)
   *       if expression.is_a?(Proc)
   *         instance_exec &expression
   *       else
   *         expression
   *       end
   *     end
   */
  rb_define_method(cStructure, "__decode_expression", cStructure_decode_expression, 1);
  /**
   * @overload __decode_expect(expect, value)
   *   Decode the given expect expression, given the field value.
   *   @param expect [Proc,Object,nil] the expression to decode
   *   @param value [Object] the field value to validate
   *   @return [Object] returns +value+ if validated. If expect is a Proc, the proc will be passed +value+
   *     as an argument and be evaluated. If expect is a scalar, +expect+ and +value+ will be tested for equality.
   *     If the result of the evaluation or the test is truthy, value is validate. Else an exception is raised.
   *   @example
   *     # Original Ruby implementation
   *     def __decode_expect(expect, value)
   *       return value if expect.nil?
   *       if expect.is_a?(Proc)
   *         raise "could not validate field value: #{value}" unless instance_exec(value, &expect)
   *       else
   *         raise "could not validate field value: #{value} expected: #{expect}" unless expect == value
   *       end
   *       return value
   *     end
   */
  rb_define_method(cStructure, "__decode_expect", cStructure_decode_expect, 2);
  /**
   * @overload __decode_seek_offset(offset, relative_offset, align, null_offset)
   *   Decode the offset and seek to this position in the active streams.
   *   @param offset [Proc,Integer,nil] the expression to decode
   *   @param relative_offset [Boolean] the offset should be relative to the structure base (+__position+)
   *   @param align [false,Integer] the required alignement of the field
   *   @param null_offset [nil,false,Integer] sentinel offset value treated as absent
   *   @return [nil,false,Integer] return nil if no offset was specified, an Integer if the active streams
   *     had to seek, or false if a null offset was computed.
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_seek_offset(offset, relative_offset, align, null_offset)
   *       cur_pos = nil
   *       if !offset
   *         return nil unless align
   *         cur_pos =
   *           if __input
   *             __input.tell
   *           elsif __output
   *             __output.tell
   *           else
   *             __cur_position
   *           end
   *         pad = cur_pos % align
   *         return nil if pad == 0
   *         cur_pos += align - pad
   *       else
   *         cur_pos = __decode_expression(offset)
   *         return false if cur_pos.nil? || cur_pos == false
   *         return false if null_offset && cur_pos == null_offset
   *         cur_pos += __position if relative_offset
   *         cur_pos +=  align - (cur_pos % align) if align && cur_pos % align > 0
   *       end
   *       __cur_position = cur_pos
   *       __input.seek(cur_pos) if __input
   *       __output.seek(cur_pos) if __output
   *       cur_pos
   *     end
   */
  rb_define_method(cStructure, "__decode_seek_offset", cStructure_decode_seek_offset, 4);
  /**
   * @overload __decode_condition(condition)
   *   Decode the condition expression
   *   @param condition [Proc,Boolean,nil] the expression to decode
   *   @return [Boolean] the field is active
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_condition(condition)
   *       return true unless condition
   *       __decode_expression(condition)
   *     end
   */
  rb_define_method(cStructure, "__decode_condition", cStructure_decode_condition, 1);
  /**
   * @overload __decode_count(count)
   *   Decode the count expression.
   *   @param count [Proc,Integer,nil] the expression to decode
   *   @return [Integer] 1 if +count+ is nil, the decoded count otherwise
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_count(count)
   *       return 1 unless count
   *       __decode_expression(count)
   *     end
   */
  rb_define_method(cStructure, "__decode_count", cStructure_decode_count, 1);
  /**
   * @overload __decode_type(type)
   *   Decode the type expression.
   *   @param type [Proc,Class] the expression to decode
   *   @return [Class] the decoded type
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_type(type)
   *       __decode_expression(type)
   *     end
   */
  rb_define_method(cStructure, "__decode_type", cStructure_decode_type, 1);
  /**
   * @overload __decode_length(length)
   *   Decode the length expression.
   *   @param length [Proc,Integer,nil] the expression to decode
   *   @return [Integer,nil] nil if the field is not a vector, or the
   *     length of the vector
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_length(length)
   *       __decode_expression(length)
   *     end
   */
  rb_define_method(cStructure, "__decode_length", cStructure_decode_length, 1);
  /**
   * @overload __decode_static_conditions(field)
   *   Sets field specific context. Return nil if the field is inactive.
   *   If the field is a sequence, only +__count+ is set, if not,
   *   +__offset+, +__condition+, +__type+, and +__count+ are
   *   also set.
   *   @param field [Field] the field descriptor
   *   @return [Integer,nil] nil if the field is inactive, the repetition count otherwise
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons
   *   @example
   *     # Original Ruby implementation
   *     def __decode_static_conditions(field)
   *       __offset = nil
   *       __condition = nil
   *       __type = nil
   *       __length = nil
   *       __count = nil
   *       unless field.sequence?
   *         __condition = __decode_condition(field.condition)
   *         return nil unless __condition
   *         __offset = __decode_seek_offset(field.offset, field.relative_offset?, field.align)
   *         return nil if __offset == false
   *         __type = __decode_type(field.type)
   *         __length = __decode_length(field.length)
   *       end
   *       __count = __decode_count(field.count)
   *     end
   */
  rb_define_method(cStructure, "__decode_static_conditions", cStructure_decode_static_conditions, 1);
  /**
   * @overload __decode_dynamic_conditions(field)
   *   Sets field repetition specific context.
   *   Namely +__offset+, +__condition+, +__type+, and +__length+
   *   should be set if the field repetition is active.
   *   @param field [Field] the field descriptor
   *   @return [Boolean] field repetition is active
   *   @note Do not overload, this is not called through the usual ruby dispatch for performance reasons.
   *   @example
   *     # Original Ruby implementation
   *     def __decode_dynamic_conditions(field)
   *       return true unless field.sequence?
   *       __offset = nil
   *       __condition = nil
   *       __type = nil
   *       __length = nil
   *       __condition = __decode_condition(field.condition)
   *       return false unless __condition
   *       __offset = __decode_seek_offset(field.offset, field.relative_offset?, field.align)
   *       return false if __offset == false
   *       __type = __decode_type(field.type)
   *       __length = __decode_length(field.length)
   *       return true
   *     end
   */
  rb_define_method(cStructure, "__decode_dynamic_conditions", cStructure_decode_dynamic_conditions, 1);

  /**
   * Restore the field specific context.
   * @return nil
   * @example
   *   # Original Ruby implementation
   *   def __restore_context
   *     __iterator = nil
   *     __type = nil
   *     __length = nil
   *     __count = nil
   *     __offset = nil
   *     __condition = nil
   *     __value = nil
   *   end
   */
  rb_define_method(cStructure, "__restore_context", cStructure_restore_context, 0);

  /**
   * @overload __convert_field(field)
   *   Load and dump the value of a structure field.
   *   @param field [Field] the field descriptor
   *   @return the field value or nil if the field was inactive
   *   @example
   *     # Original Ruby implementation
   *     def __convert_field(field)
   *       return nil if __decode_static_conditions(field).nil?
   *       vs = __count.times.collect do |it|
   *         __iterator = it
   *         if __decode_dynamic_conditions(field)
   *           __value = __type::convert(__input, __output, input_endian: __input_endian, output_endian: __output_endian, parent: self, index: it, length: __length)
   *           __decode_expect(field.expect, __value)
   *         else
   *           nil
   *         end
   *       end
   *       __restore_context
   *       vs = vs.first unless field.count
   *       vs
   *     end
   */
  rb_define_method(cStructure, "__convert_field", cStructure_convert_field, 1);
  /**
   * @overload __load_field(field)
   *   Load the value of a structure field.
   *   @param field [Field] the field descriptor
   *   @return the field value or nil if the field was inactive
   *   @example
   *     # Original Ruby implementation
   *     def __load_field(field)
   *       return nil if __decode_static_conditions(field).nil?
   *       vs = __count.times.collect do |it|
   *         __iterator = it
   *         if __decode_dynamic_conditions(field)
   *           __value = __type::load(__input, endian: __input_endian, parent: self, index: it, length: __length)
   *           __decode_expect(field.expect, __value)
   *         else
   *           nil
   *         end
   *       end
   *       __restore_context
   *       vs = vs.first unless field.count
   *       vs
   *     end
   */
  rb_define_method(cStructure, "__load_field", cStructure_load_field, 1);
  /**
   * @overload __dump_field(value, field)
   *   Dump the value of a structure field.
   *   @param value the field value
   *   @param field [Field] the field descriptor
   *   @return nil
   *   @example
   *     # Original Ruby implementation
   *     def __dump_field(vs, field)
   *       return nil if __decode_static_conditions(field).nil?
   *       vs = [vs] unless field.count
   *       __count.times do |it|
   *         __iterator = it
   *         if __decode_dynamic_conditions(field)
   *           __value = vs[it]
   *           __decode_expect(field.expect, __value)
   *           __type::dump(__value, __output, endian: __output_endian, parent: self, index: it, length: __length)
   *         end
   *       end
   *       __restore_context
   *     end
   */
  rb_define_method(cStructure, "__dump_field", cStructure_dump_field, 2);
  /**
   * @overload __shape_field(value, kind, field)
   *   Return the shape of the structure field.
   *   @param value the field value
   *   @param kind [Class] the class of the shape required
   *   @param field [Field] the field descriptor
   *   @return [nil,kind,Array<kind>] the field shape, or nil if the field was inactive
   *   @example
   *     # Original Ruby implementation
   *     def __shape_field(vs, kind, field)
   *       return nil if __decode_static_conditions(field).nil?
   *       vs = [vs] unless field.count
   *       vs = vs.each_with_index.collect do |v, it|
   *         __iterator = it
   *         if __decode_dynamic_conditions(field)
   *           sh = __type.shape(v, previous_offset: __cur_position, kind: kind, length: __length, parent: self, index: it)
   *           __cur_position = sh.last + 1 if sh.last && sh.last >= 0
   *           sh
   *         end
   *       end
   *       __restore_context
   *       vs = field.count ? kind.new(vs) : vs.first
   *       vs
   *     end
   */
  rb_define_method(cStructure, "__shape_field", cStructure_shape_field, 3);

  /**
   * Load the fields of the structure. The load state must
   * have been set beforehand.
   * @return [Structure] self
   * @example
   *   # Original Ruby implementation
   *   def __load_fields
   *     field = nil
   *     begin
   *       __fields.each { |field|
   *         send("#{field.name}=", __load_field(field))
   *       }
   *     rescue
   *       STDERR.puts "#{self.class}: #{field.name}(#{field.type})"
   *       raise
   *     end
   *     self
   *   end
   */
  rb_define_method(cStructure, "__load_fields", cStructure_load_fields, 0);
  /**
   * Dump the fields of the structure. The dump state must
   * have been set beforehand.
   * @return [Structure] self
   * @example
   *   # Original Ruby implementation
   *   def __dump_fields
   *     field = nil
   *     begin
   *       __fields.each { |field|
   *         __dump_field(send(field.name), field)
   *       }
   *     rescue
   *       STDERR.puts "#{self.class}: #{field.name}(#{field.type})"
   *       raise
   *     end
   *     self
   *   end
   */
  rb_define_method(cStructure, "__dump_fields", cStructure_dump_fields, 0);
  /**
   * Convert the fields of the structure. The conversion
   * state must have been set beforehand.
   * @return [Structure] self
   * @example
   *   # Original Ruby implementation
   *   def __convert_fields
   *     field = nil
   *     begin
   *       __fields.each { |field|
   *         send("#{field.name}=", __convert_field(field))
   *       }
   *     rescue
   *       STDERR.puts "#{self.class}: #{field.name}(#{field.type})"
   *       raise
   *     end
   *     self
   *   end
   */
  rb_define_method(cStructure, "__convert_fields", cStructure_convert_fields, 0);
  /**
   * @overload __shape_fields(kind)
   *   Return the shape of the structure fields in a Hash, indexed by the fields' names.
   *   The size state must have been set beforehand.
   *   @param kind [Class] the kind of structure to create
   *   @return [Hash{Symbol=>kind}] the fields shape
   *   @example
   *     # Original Ruby implementation
   *     def __shape_fields(kind)
   *       members = {}
   *       field = nil
   *       begin
   *         __fields.each { |field|
   *           members[field.name] = __shape_field(send(field.name), kind, field)
   *         }
   *       rescue
   *         LibBin.output.puts "#{self.class}: #{field.name}(#{field.type})" if LibBin.output
   *         raise
   *       end
   *       return members
   *     end
   */
  rb_define_method(cStructure, "__shape_fields", cStructure_shape_fields, 1);

  /**
   * @overload __load(input, endian: nil, parent: nil, index: nil)
   *   Fill in the structure by loading it from +input+.
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load the structure from
   *   @param endian [:little, :big, nil] the endianness of +input+
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank this structure
   *   @return [Structure] self
   *   @example
   *     # Original Ruby implementation
   *     def __load(input, endian: nil, parent: nil, index: nil)
   *       __set_load_state(input, endian: endian, parent: parent, index: index)
   *       __load_fields
   *       __unset_load_state
   *       self
   *     end
   */
  rb_define_method(cStructure, "__load", cStructure_load, -1);
  /**
   * @overload __dump(output, endian: nil, parent: nil, index: nil)
   *   Dump the structure to +output+.
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump the structure to
   *   @param endian [:little, :big, nil] the endianness of +output+
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank this structure
   *   @return [Structure] self
   *   @example
   *     # Original Ruby implementation
   *     def __dump(output, endian: nil, parent: nil, index: nil)
   *       __set_dump_state(output, endian: endian, parent: parent, index: index)
   *       __dump_fields
   *       __unset_dump_state
   *       self
   *     end
   */
  rb_define_method(cStructure, "__dump", cStructure_dump, -1);
  /**
   * @overload __convert(input, output, input_endian: nil, output_endian: nil, parent: nil, index: nil)
   *   Fill in the structure by loading it from +input+ and
   *   dumping it to +output+.
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load the structure from
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump the structure to
   *   @param input_endian [:little, :big, nil] the endianness of +input+
   *   @param output_endian [:little, :big, nil] the endianness of +output+
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank this structure
   *   @return [Structure] self
   *   @example
   *     # Original Ruby implementation
   *     def __convert(input, output, input_endian: nil, output_endian: nil, parent: nil, index: nil)
   *       __set_convert_state(input, output, input_endian: input_endian, output_endian: output_endian, parent: parent, index: index)
   *       __convert_fields
   *       __unset_convert_state
   *       self
   *     end
   */
  rb_define_method(cStructure, "__convert", cStructure_convert, -1);
  /**
   * @overload __shape(previous_offset: 0, parent: nil, index: nil, kind: DataShape)
   *   Return the shape of the structure.
   *   @param previous_offset [Integer] the base position of the field
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank of this structure
   *   @param kind [Class] the kind of shape object to create
   *   @return [kind, nil] the shape of the structure
   *   @example
   *     # Original Ruby implementation
   *     def __shape(previous_offset: 0, parent: nil, index: nil, kind: DataShape)
   *       __set_size_state(previous_offset: previous_offset, parent: parent, index: index)
   *       members = __shape_fields(kind)
   *       __unset_size_state
   *       return nil if members.values.compact.size <= 0
   *       kind::new(members)
   *     end
   */
  rb_define_method(cStructure, "__shape", cStructure_shape, -1);

  /**
   * @overload load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
   *   Load a structure from +input+.
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load the structure from
   *   @param endian [:little, :big, nil] the endianness of +input+ (defaults to class endian or {LibBin.default_endian})
   *   @param length [Integer, :eof, nil] if given, the length of the vector of structures (or +:eof+)
   *   @param offset [Integer, nil] optional byte offset to seek/slice before loading
   *   @param limit [Integer, nil] optional hard byte limit enforced for the read
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank of this structure
   *   @return [Structure, Array<Structure>] a new structure, or
   *     an array of structures if length was specified
   *   @example
   *     # Original Ruby implementation
   *     def self.load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
   *       if length
   *         length.times.collect {
   *           self.new.__load(input, endian: endian, parent: parent, index: index)
   *         }
   *       else
   *         self.new.__load(input, endian: endian, parent: parent, index: index)
   *       end
   *     end
   */
  rb_define_singleton_method(cStructure, "load", cStructure_singl_load, -1);
  /**
   * @overload dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
   *   Dump a structure to +output+.
   *   @param value [Structure, Array<Structure>] the structure or array of structures to dump
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump the structure to
   *   @param endian [:little, :big, nil] the endianness of +output+ (defaults to class endian or {LibBin.default_endian})
   *   @param length [Integer, nil] if given, the length of the vector of structures
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank of this structure
   *   @return [Structure, Array<Structure>] +value+
   *   @example
   *     # Original Ruby implementation
   *     def self.dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
   *       if length
   *         length.times.each { |i|
   *           value[i].__dump(output, endian: endian, parent: parent, index: index)
   *         }
   *         value
   *       else
   *         value.__dump(output, endian: endian, parent: parent, index: index)
   *       end
   *     end
   */
  rb_define_singleton_method(cStructure, "dump", cStructure_singl_dump, -1);
  /**
   * @overload convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
   *   Convert a structure by loading it from +input+ and
   *   dumping it to +output+. Returns the loaded structure.
   *   @param input [IO, String, StringIO, IO::Buffer] the stream or buffer to load the structure from
   *   @param output [IO, String, StringIO, IO::Buffer] the stream or buffer to dump the structure to
   *   @param input_endian [:little, :big, nil] the endianness of +input+
   *   @param output_endian [:little, :big, nil] the endianness of +output+ (defaults to opposite of input)
   *   @param length [Integer, :eof, nil] if given, the length of the vector of structures (or +:eof+)
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank of this structure
   *   @return [Structure, Array<Structure>] a new structure, or
   *     an array of structures if length was specified
   *   @example
   *     # Original Ruby implementation
   *     def self.convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
   *       if length
   *         length.times.collect {
   *           self.new.__convert(input, output, input_endian: input_endian, output_endian: output_endian, parent: parent, index: index)
   *         }
   *       else
   *         self.new.__convert(input, output, input_endian: input_endian, output_endian: output_endian, parent: parent, index: index)
   *       end
   *     end
   */
  rb_define_singleton_method(cStructure, "convert", cStructure_singl_convert, -1);
  /**
   * @overload shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
   *   Return the shape of the value.
   *   @param value [Structure, Array<Structure>, nil] the structure value to get the shape of
   *   @param previous_offset [Integer] the base position of the field
   *   @param kind [Class] the kind of shape object to create
   *   @param length [Integer, :eof, nil] if given, the length of the vector of structures
   *   @param parent [Structure] if given, the parent of the structure
   *   @param index [Integer] if given, the structure is repeated and +index+ is the rank of this structure
   *   @return [kind, nil] the shape of the structure
   *   @example
   *     # Original Ruby implementation
   *     def self.shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
   *       if length
   *         kind.new(length.times.collect { |i|
   *           value[i].__shape(previous_offset: previous_offset, parent: parent, index: index, kind: kind)
   *         })
   *       else
   *         value.__shape(previous_offset: previous_offset, parent: parent, index: index, kind: kind)
   *       end
   *     end
   */
  rb_define_singleton_method(cStructure, "shape", cStructure_singl_shape, -1);
}

static VALUE pghalf_from_string_p(VALUE self, VALUE str, VALUE pack_str) {
  (void)self;
  Check_Type(str, T_STRING);
  Check_Type(pack_str, T_STRING);
  VALUE arr = rb_funcall(str, id_unpack, 1, pack_str);
  uint16_t val = NUM2USHORT(rb_funcall(arr, id_first, 0));

  return DBL2NUM(pghalf_to_double(val));
}

static VALUE half_from_string_p(VALUE self, VALUE str, VALUE pack_str) {
  (void)self;
  Check_Type(str, T_STRING);
  Check_Type(pack_str, T_STRING);
  VALUE arr = rb_funcall(str, id_unpack, 1, pack_str);
  uint16_t val = NUM2USHORT(rb_funcall(arr, id_first, 0));

  return DBL2NUM(half_to_double(val));
}

static VALUE pghalf_to_string_p(VALUE self, VALUE number, VALUE pack_str) {
  (void)self;
  Check_Type(pack_str, T_STRING);
  uint16_t res = pghalf_from_double(NUM2DBL(number));
  VALUE arr = rb_ary_new3(1, UINT2NUM(res));

  return rb_funcall(arr, id_pack, 1, pack_str);
}

static VALUE half_to_string_p(VALUE self, VALUE number, VALUE pack_str) {
  (void)self;
  Check_Type(pack_str, T_STRING);
  uint16_t res = half_from_double(NUM2DBL(number));
  VALUE arr = rb_ary_new3(1, UINT2NUM(res));

  return rb_funcall(arr, id_pack, 1, pack_str);
}

static inline VALUE init_pinned_const(VALUE obj) {
  rb_obj_freeze(obj);
  rb_gc_register_mark_object(obj);
#ifdef HAVE_RB_RACTOR_MAKE_SHAREABLE
  rb_ractor_make_shareable(obj);
#endif
  return obj;
}

static void define_cField(void) {
  id_gsub = rb_intern("gsub");
  id_eval = rb_intern("eval");

  rb_field_eval_binding = rb_eval_string(
    "module LibBin; class Structure; lambda { binding }.call; end; end");
  rb_gc_register_mark_object(rb_field_eval_binding);

  VALUE pat = rb_str_new_cstr("(?<![\\w.])\\.\\.(?=[\\\\.]|$)");
  RB_GC_GUARD(pat);
  rb_re_dot_dot = init_pinned_const(rb_reg_new_str(pat, 0));
  rb_str___parent = init_pinned_const(rb_str_new_cstr("__parent"));
  rb_str_backslash = init_pinned_const(rb_str_new_cstr("\\"));
  rb_str_dot = init_pinned_const(rb_str_new_cstr("."));

  cField = rb_define_class_under(cStructure, "Field", rb_cObject);
  rb_define_alloc_func(cField, cField_alloc);
  /**
   * @overload initialize(name, type, length, count, offset, sequence, condition, relative_offset, align, expect, null_offset, byte_size)
   *   @param name [Symbol, String, nil] the name of the field (or +nil+ for anonymous padding directives).
   *   @param type [Class, String, Proc] the type of the field, as a Class, or
   *     as a String or Proc that will be evaluated in the context of the
   *     {Structure} instance.
   *   @param length [nil, Integer, String, Proc] if given, consider the field a
   *     vector of the type. The length is either a constant Integer of a
   *     String or Proc that will be evaluated in the context of the
   *     {Structure} instance.
   *   @param count [nil, Integer, String, Proc] if given, consider the field is
   *     repeated count times. The count is either a constant Integer of a
   *     String or Proc that will be evaluated in the context of the
   *     {Structure} instance.
   *   @param offset [nil, integer, String, Proc] if given, the absolute offset in
   *     the file, or the offset from the parent position, where the field can
   *     be found. See relative offset. The offset is either a constant
   *     Integer of a String or Proc that will be evaluated in the context
   *     of the {Structure} instance.
   *   @param sequence [Boolean] if true, +type+, +length+, +offset+, and
   *     +condition+ are evaluated for each repetition.
   *   @param condition [nil, String, Proc] if given, the field, or repetition of the
   *     field can be conditionally present. The condition will be evaluated in
   *     the context of the {Structure} instance.
   *   @param relative_offset [Boolean] consider the +offset+ relative to
   *     the field +parent+.
   *   @param align [nil, Integer] if given, align the field. If given as an
   *     Integer it must be a power of 2. Else the field is aligned to the
   *     field's type preferred alignment
   *   @param expect [nil, Proc, Object] if given as a Proc the proc must
   *     evaluate to a truthy value or an exception will be raised. Else, the
   *     object will be tested for equality, and an exception will be raised if
   *     objects were not equal. Proc is evaluated in the context of the {Structure}
   *     instance and #__value will be set. Each repetition is validated.
   *   @param null_offset [nil, false, Integer] offset sentinel treated as absent.
   *   @param byte_size [nil, Integer, String, Proc] bounded byte window size for reading/writing the field.
   *   @return [Field] new Field
   */
  rb_define_method(cField, "initialize", cField_initialize, 12);
  DEFINE_FIELD_STATE_GETTER(name);
  DEFINE_FIELD_STATE_GETTER(type);
  DEFINE_FIELD_STATE_GETTER(length);
  DEFINE_FIELD_STATE_GETTER(count);
  DEFINE_FIELD_STATE_GETTER(offset);
  DEFINE_FIELD_STATE_GETTER_BOOL(sequence);
  DEFINE_FIELD_STATE_GETTER(condition);
  DEFINE_FIELD_STATE_GETTER_BOOL(relative_offset);
  DEFINE_FIELD_STATE_GETTER(align);
  DEFINE_FIELD_STATE_GETTER(expect);
  DEFINE_FIELD_STATE_GETTER(null_offset);
  DEFINE_FIELD_STATE_GETTER(byte_size);
}

void Init_libbin_c(void) {
#ifdef HAVE_RB_EXT_RACTOR_SAFE
  rb_ext_ractor_safe(true);
#endif
  rb_require("stringio");
  mLibBin = rb_define_module("LibBin");

  eLibBinError = rb_define_class_under(mLibBin, "Error", rb_eRuntimeError);
  eLibBinEOFError = rb_define_class_under(mLibBin, "EOFError", eLibBinError);
  eLibBinValidationError = rb_define_class_under(mLibBin, "ValidationError", eLibBinError);
  eLibBinAlignmentError = rb_define_class_under(mLibBin, "AlignmentError", eLibBinError);

  id_ivar_structure = rb_intern("@structure");
  id_ivar_field = rb_intern("@field");
  id_ivar_offset = rb_intern("@offset");
  id_ivar_index = rb_intern("@index");

  /**
   * @overload half_from_string(str, unpack_str)
   *   Load (unpacks) a half precision floating point.
   *   @param str [String] the strin to read the  number from
   *   @param unpack_str [String] the unpack format of the underlying 16bit integer
   *   @return [Float] the ruby representation of the value
   *   @example
   *     # Read a half precision floating point value stored in 'str' in little endian fashion
   *     value = half_from_string(str, "S<")
   */
  rb_define_module_function(mLibBin, "half_from_string", half_from_string_p, 2);
  /**
   * @overload half_to_string(value, pack_str)
   *   Convert a Numeric value to a half precision floating point and pack it into a string.
   *   @param value [Numeric] the number to convert
   *   @param pack_str [String] the pack format to store the underlying 16 bit integer representation of the value
   *   @return [String] the packed half precision value
   *   @example
   *     # Stores a number as a half precision floating point value in a big endian fashion
   *     str = half_to_string(value, "S>")
   */
  rb_define_module_function(mLibBin, "half_to_string", half_to_string_p, 2);
  /**
   * @overload pghalf_from_string(str, unpack_str)
   *   Load (unpacks) a half precision floating point as used by PlatinumGames in some formats.
   *   @param str [String] the strin to read the  number from
   *   @param unpack_str [String] the unpack format of the underlying 16bit integer
   *   @return [Float] the ruby representation of the value
   *   @example
   *     # Read a half precision floating point value stored in 'str' in little endian fashion
   *     half_from_string(str, "S<")
   */
  rb_define_module_function(mLibBin, "pghalf_from_string", pghalf_from_string_p, 2);
  /**
   * @overload pghalf_to_string(value, pack_str)
   *   Convert a Numeric value to a half precision floating point as used by PlatinumGames in some formats, and pack it into a string.
   *   @param value [Numeric] the number to convert
   *   @param pack_str [String] the pack format to store the underlying 16 bit integer representation of the value
   *   @return [String] the packed half precision value
   *   @example
   *     # Stores a number as a half precision floating point value in a big endian fashion
   *     str = half_to_string(value, "S>")
   */
  rb_define_module_function(mLibBin, "pghalf_to_string", pghalf_to_string_p, 2);
  cDataRange = rb_define_class_under(mLibBin, "DataRange", rb_cObject);
  cDataShape = rb_define_class_under(mLibBin, "DataShape", cDataRange);
  define_cStructure();
  define_cField();
  define_cScalar();
}
