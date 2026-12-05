#ifndef LIBBIN_IO_H__
#define LIBBIN_IO_H__

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "ruby.h"

#if defined(HAVE_RUBY_IO_BUFFER_H) && \
    defined(HAVE_RB_IO_BUFFER_GET_BYTES) && \
    defined(HAVE_RB_IO_BUFFER_GET_BYTES_FOR_READING) && \
    defined(HAVE_RB_IO_BUFFER_GET_BYTES_FOR_WRITING)
#define LIBBIN_HAVE_IO_BUFFER 1
#include "ruby/io/buffer.h"
#endif

typedef enum {
  LIBBIN_IO_GENERIC = 0,
  LIBBIN_IO_STRINGIO = 1,
  LIBBIN_IO_STRING = 2,
  LIBBIN_IO_BUFFER = 3
} libbin_io_kind_t;

typedef struct {
  VALUE io;               /* original Ruby IO / StringIO / String / IO::Buffer */
  VALUE buf_str;          /* backing Ruby String for STRINGIO / STRING, else Qnil */
  ptrdiff_t pos;          /* current byte cursor */
  libbin_io_kind_t kind;
  uint8_t writable;       /* 0 = read, 1 = write */
  uint8_t dirty;          /* 1 = StringIO#pos needs syncing back to Ruby */
} libbin_io_t;

extern ID id_read;
extern ID id_write;
extern ID id_tell;
extern ID id_seek;
extern ID id_readline;
extern ID id_string;
extern ID id_pos;
extern ID id_pos_eq;
extern ID id_closed_read_p;
extern ID id_closed_write_p;
extern ID id_StringIO;
extern VALUE rb_str_nul;
extern VALUE cStringIO_cached;

static inline VALUE libbin_get_stringio_class(void) {
  if (NIL_P(cStringIO_cached) && rb_const_defined(rb_cObject, id_StringIO)) {
    cStringIO_cached = rb_const_get(rb_cObject, id_StringIO);
  }
  return cStringIO_cached;
}

static inline void libbin_io_init(libbin_io_t *bio, VALUE io, int writable) {
  bio->io = io;
  bio->buf_str = Qnil;
  bio->pos = 0;
  bio->kind = LIBBIN_IO_GENERIC;
  bio->writable = (uint8_t)writable;
  bio->dirty = 0;

  if (NIL_P(io))
    return;

  if (RB_TYPE_P(io, T_STRING)) {
    if (writable)
      rb_check_frozen(io);
    bio->kind = LIBBIN_IO_STRING;
    bio->buf_str = io;
    bio->pos = 0;
    return;
  }

  VALUE cStringIO = libbin_get_stringio_class();
  if (!NIL_P(cStringIO) && rb_obj_class(io) == cStringIO) {
    VALUE closed = rb_funcall(io, writable ? id_closed_write_p : id_closed_read_p, 0);
    if (!RTEST(closed)) {
      VALUE str = rb_funcall(io, id_string, 0);
      if (RB_TYPE_P(str, T_STRING) && (!writable || !OBJ_FROZEN(str))) {
        ptrdiff_t pos = NUM2LL(rb_funcall(io, id_pos, 0));
        if (pos >= 0) {
          bio->kind = LIBBIN_IO_STRINGIO;
          bio->buf_str = str;
          bio->pos = pos;
          bio->dirty = 0;
          return;
        }
      }
    }
    return;
  }

#ifdef LIBBIN_HAVE_IO_BUFFER
  if (rb_obj_class(io) == rb_cIOBuffer) {
    bio->kind = LIBBIN_IO_BUFFER;
    bio->pos = 0;
    return;
  }
#endif
}

static inline void libbin_io_init_generic(libbin_io_t *bio, VALUE io, int writable) {
  bio->io = io;
  bio->buf_str = Qnil;
  bio->pos = 0;
  bio->kind = LIBBIN_IO_GENERIC;
  bio->writable = (uint8_t)writable;
  bio->dirty = 0;
}

static inline void libbin_io_sync_to_ruby(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO && bio->dirty) {
    rb_funcall(bio->io, id_pos_eq, 1, LL2NUM(bio->pos));
    bio->dirty = 0;
  }
}

static inline void libbin_io_sync_from_ruby(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO) {
    VALUE str = rb_funcall(bio->io, id_string, 0);
    if (!RB_TYPE_P(str, T_STRING) || (bio->writable && OBJ_FROZEN(str))) {
      bio->kind = LIBBIN_IO_GENERIC;
      bio->buf_str = Qnil;
      bio->dirty = 0;
      return;
    }
    ptrdiff_t pos = NUM2LL(rb_funcall(bio->io, id_pos, 0));
    if (pos < 0) {
      bio->kind = LIBBIN_IO_GENERIC;
      bio->buf_str = Qnil;
      bio->dirty = 0;
      return;
    }
    bio->buf_str = str;
    bio->pos = pos;
    bio->dirty = 0;
  }
}

static inline ptrdiff_t libbin_io_tell(libbin_io_t *bio) {
  if (bio->kind != LIBBIN_IO_GENERIC)
    return bio->pos;
  return NUM2LL(rb_funcall(bio->io, id_tell, 0));
}

static inline void libbin_io_seek(libbin_io_t *bio, ptrdiff_t pos) {
  if (bio->kind != LIBBIN_IO_GENERIC && pos >= 0) {
    bio->pos = pos;
    bio->dirty = 1;
    return;
  }
  libbin_io_sync_to_ruby(bio);
  rb_funcall(bio->io, id_seek, 1, LL2NUM(pos));
  libbin_io_sync_from_ruby(bio);
}

static inline const char *libbin_io_read_bytes(libbin_io_t *bio, size_t cnt, VALUE *guard) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    if (cnt == 0) {
      *guard = Qnil;
      return "";
    }
    VALUE str = bio->buf_str;
    long len = RSTRING_LEN(str);
    if (bio->pos < 0 || (size_t)bio->pos > (size_t)len || cnt > (size_t)len - (size_t)bio->pos) {
      long got = (bio->pos >= 0 && bio->pos < len) ? (len - (long)bio->pos) : 0L;
      rb_raise(rb_eRuntimeError, "could not read enough data: got %ld needed %zu", got, cnt);
    }
    const char *ptr = RSTRING_PTR(str) + bio->pos;
    bio->pos += (ptrdiff_t)cnt;
    bio->dirty = 1;
    *guard = str;
    return ptr;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    if (cnt == 0) {
      *guard = Qnil;
      return "";
    }
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base || bio->pos < 0 || (size_t)bio->pos > size || cnt > size - (size_t)bio->pos) {
      long got = (raw_base && bio->pos >= 0 && (size_t)bio->pos < size) ? (long)(size - (size_t)bio->pos) : 0L;
      rb_raise(rb_eRuntimeError, "could not read enough data: got %ld needed %zu", got, cnt);
    }
    const void *base;
    rb_io_buffer_get_bytes_for_reading(bio->io, &base, &size);
    const char *ptr = (const char *)base + bio->pos;
    bio->pos += (ptrdiff_t)cnt;
    *guard = bio->io;
    return ptr;
  }
#endif
  VALUE str = rb_funcall(bio->io, id_read, 1, ULL2NUM(cnt));
  if (NIL_P(str) || (size_t)RSTRING_LEN(str) < cnt)
    rb_raise(rb_eRuntimeError,
        "could not read enough data: got %ld needed %zu",
        NIL_P(str) ? 0L : RSTRING_LEN(str), cnt);
  *guard = str;
  return RSTRING_PTR(str);
}

static inline void libbin_str_ensure_space(VALUE str, size_t pos, size_t cnt) {
  size_t end_pos = pos + cnt;
  long cur_len = RSTRING_LEN(str);
  if (end_pos > (size_t)cur_len) {
#ifdef HAVE_RB_STR_CAPACITY
    size_t capa = rb_str_capacity(str);
    if (end_pos > capa) {
      size_t new_capa = capa < 64 ? 64 : capa;
      while (new_capa < end_pos)
        new_capa *= 2;
      rb_str_modify_expand(str, (long)(new_capa - (size_t)cur_len));
    } else {
      rb_str_modify(str);
    }
#else
    rb_str_modify_expand(str, (long)(end_pos - (size_t)cur_len));
#endif
    rb_str_set_len(str, (long)end_pos);
    if (pos > (size_t)cur_len)
      memset(RSTRING_PTR(str) + cur_len, 0, pos - (size_t)cur_len);
  } else {
    rb_str_modify(str);
  }
}

static inline void libbin_io_write_bytes(libbin_io_t *bio, const void *src, size_t cnt) {
  if (cnt == 0)
    return;
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    libbin_str_ensure_space(str, (size_t)bio->pos, cnt);
    memcpy(RSTRING_PTR(str) + bio->pos, src, cnt);
    bio->pos += (ptrdiff_t)cnt;
    bio->dirty = 1;
    return;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &base, &size);
    size_t end_pos = (size_t)bio->pos + cnt;
    if (!base || end_pos > size)
      rb_io_buffer_resize(bio->io, end_pos);
    rb_io_buffer_get_bytes_for_writing(bio->io, &base, &size);
    memcpy((char *)base + bio->pos, src, cnt);
    bio->pos = (ptrdiff_t)end_pos;
    return;
  }
#endif
  VALUE str = rb_str_new((const char *)src, (long)cnt);
  rb_funcall(bio->io, id_write, 1, str);
}

static inline void libbin_io_write_zeros(libbin_io_t *bio, size_t cnt) {
  if (cnt == 0)
    return;
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    libbin_str_ensure_space(str, (size_t)bio->pos, cnt);
    memset(RSTRING_PTR(str) + bio->pos, 0, cnt);
    bio->pos += (ptrdiff_t)cnt;
    bio->dirty = 1;
    return;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &base, &size);
    size_t end_pos = (size_t)bio->pos + cnt;
    if (!base || end_pos > size)
      rb_io_buffer_resize(bio->io, end_pos);
    rb_io_buffer_get_bytes_for_writing(bio->io, &base, &size);
    memset((char *)base + bio->pos, 0, cnt);
    bio->pos = (ptrdiff_t)end_pos;
    return;
  }
#endif
  VALUE str = rb_str_buf_new((long)cnt);
  rb_str_set_len(str, (long)cnt);
  memset(RSTRING_PTR(str), 0, cnt);
  rb_funcall(bio->io, id_write, 1, str);
}

static inline VALUE libbin_io_readline_nul(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    long len = RSTRING_LEN(str);
    if (bio->pos >= 0 && bio->pos < len) {
      const char *start = RSTRING_PTR(str) + bio->pos;
      size_t rem = (size_t)(len - bio->pos);
      const char *nul = (const char *)memchr(start, '\0', rem);
      size_t take = nul ? (size_t)(nul - start) + 1 : rem;
      VALUE res = rb_str_new(start, (long)take);
      bio->pos += (ptrdiff_t)take;
      bio->dirty = 1;
      RB_GC_GUARD(str);
      return res;
    }
    if (bio->kind == LIBBIN_IO_STRING)
      rb_raise(rb_eEOFError, "end of file reached");
    /* StringIO at/past EOF: delegate to Ruby StringIO#readline("\0") for exact EOFError */
    libbin_io_sync_to_ruby(bio);
    return rb_funcall(bio->io, id_readline, 1, rb_str_nul);
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base || bio->pos < 0 || (size_t)bio->pos >= size)
      rb_raise(rb_eEOFError, "end of file reached");
    const void *base;
    rb_io_buffer_get_bytes_for_reading(bio->io, &base, &size);
    const char *start = (const char *)base + bio->pos;
    size_t rem = size - (size_t)bio->pos;
    const char *nul = (const char *)memchr(start, '\0', rem);
    size_t take = nul ? (size_t)(nul - start) + 1 : rem;
    VALUE res = rb_str_new(start, (long)take);
    bio->pos += (ptrdiff_t)take;
    return res;
  }
#endif
  return rb_funcall(bio->io, id_readline, 1, rb_str_nul);
}

#endif
