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
  ptrdiff_t end_limit;    /* exclusive upper bound when >= 0, else -1 (unbounded) */
  libbin_io_kind_t kind;
  uint8_t writable;       /* 0 = read, 1 = write */
  uint8_t dirty;          /* 1 = StringIO#pos needs syncing back to Ruby */
  uint8_t non_seekable;   /* 1 = pipe / gzip / custom stream without working tell/seek */
  uint8_t has_tell;       /* 1 = io.tell succeeded during probe */
} libbin_io_t;

extern ID id_read;
extern ID id_write;
extern ID id_tell;
extern ID id_seek;
extern ID id_readline;
extern ID id_eof_p;
extern ID id_string;
extern ID id_pos;
extern ID id_pos_eq;
extern ID id_closed_read_p;
extern ID id_closed_write_p;
extern ID id_StringIO;
extern VALUE rb_str_nul;
extern VALUE cStringIO_cached;
extern VALUE eLibBinEOFError;

static VALUE libbin_protect_tell_call(VALUE io) {
  return rb_funcall(io, id_tell, 0);
}

static inline int libbin_try_tell_io(VALUE io, ptrdiff_t *out_pos) {
  if (NIL_P(io) || !rb_respond_to(io, id_tell))
    return 0;
  int state = 0;
  VALUE res = rb_protect(libbin_protect_tell_call, io, &state);
  if (state) {
    VALUE err = rb_errinfo();
    if (rb_obj_is_kind_of(err, rb_eSystemCallError) ||
        rb_obj_is_kind_of(err, rb_eNotImpError) ||
        rb_obj_is_kind_of(err, rb_eNoMethodError)) {
      rb_set_errinfo(Qnil);
      return 0;
    }
    rb_jump_tag(state);
  }
  *out_pos = NUM2LL(res);
  return 1;
}

static inline VALUE libbin_get_stringio_class(void) {
  return cStringIO_cached;
}

static inline void libbin_io_init_generic_raw(libbin_io_t *bio, VALUE io, int writable) {
  bio->io = io;
  bio->buf_str = Qnil;
  bio->pos = 0;
  bio->end_limit = -1;
  bio->kind = LIBBIN_IO_GENERIC;
  bio->writable = (uint8_t)writable;
  bio->dirty = 0;
  bio->non_seekable = 0;
  bio->has_tell = 0;
}

static inline void libbin_io_init_generic(libbin_io_t *bio, VALUE io, int writable) {
  libbin_io_init_generic_raw(bio, io, writable);
  if (!NIL_P(io)) {
    ptrdiff_t pos = 0;
    if (libbin_try_tell_io(io, &pos)) {
      bio->pos = pos;
      bio->has_tell = 1;
      if (!rb_respond_to(io, id_seek))
        bio->non_seekable = 1;
    } else {
      bio->non_seekable = 1;
    }
  }
}

static inline void libbin_io_init(libbin_io_t *bio, VALUE io, int writable) {
  bio->io = io;
  bio->buf_str = Qnil;
  bio->pos = 0;
  bio->end_limit = -1;
  bio->kind = LIBBIN_IO_GENERIC;
  bio->writable = (uint8_t)writable;
  bio->dirty = 0;
  bio->non_seekable = 0;
  bio->has_tell = 0;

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

  libbin_io_init_generic(bio, io, writable);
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
  } else if (bio->kind == LIBBIN_IO_GENERIC && bio->non_seekable && bio->has_tell) {
    ptrdiff_t pos = 0;
    if (libbin_try_tell_io(bio->io, &pos))
      bio->pos = pos;
  }
}

static inline ptrdiff_t libbin_io_tell(libbin_io_t *bio) {
  if (bio->kind != LIBBIN_IO_GENERIC || bio->non_seekable)
    return bio->pos;
  return NUM2LL(rb_funcall(bio->io, id_tell, 0));
}

static inline void libbin_io_check_bounds(ptrdiff_t pos, size_t len, size_t cnt) {
  if (pos < 0 || (size_t)pos > len || cnt > len - (size_t)pos) {
    long got = (pos >= 0 && (size_t)pos < len) ? (long)(len - (size_t)pos) : 0L;
    rb_raise(eLibBinEOFError, "could not read enough data: got %ld needed %zu", got, cnt);
  }
}

#ifdef LIBBIN_HAVE_IO_BUFFER
static inline char *libbin_io_buffer_prepare_write(VALUE io, ptrdiff_t pos, size_t cnt, size_t *out_end) {
  void *base = NULL;
  size_t size = 0;
  rb_io_buffer_get_bytes(io, &base, &size);
  size_t end_pos = (size_t)pos + cnt;
  if (!base || end_pos > size)
    rb_io_buffer_resize(io, end_pos);
  rb_io_buffer_get_bytes_for_writing(io, &base, &size);
  *out_end = end_pos;
  return (char *)base + pos;
}
#endif

static inline ptrdiff_t libbin_io_effective_end(const libbin_io_t *bio, size_t actual_len) {
  if (bio->end_limit >= 0 && (size_t)bio->end_limit < actual_len)
    return bio->end_limit;
  return (ptrdiff_t)actual_len;
}

static inline void libbin_io_check_generic_limit(libbin_io_t *bio, size_t cnt) {
  if (bio->end_limit < 0)
    return;
  ptrdiff_t pos = libbin_io_tell(bio);
  size_t rem = (pos >= 0 && pos < bio->end_limit) ? (size_t)(bio->end_limit - pos) : 0;
  if (cnt > rem)
    rb_raise(eLibBinEOFError, "could not read enough data: got %zu needed %zu", rem, cnt);
}

static inline int libbin_io_eof(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(bio->buf_str));
    return bio->pos < 0 || bio->pos >= eff;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base)
      return 1;
    ptrdiff_t eff = libbin_io_effective_end(bio, size);
    return bio->pos < 0 || bio->pos >= eff;
  }
#endif
  if (bio->end_limit >= 0) {
    ptrdiff_t pos = libbin_io_tell(bio);
    if (pos >= bio->end_limit)
      return 1;
  }
  return RTEST(rb_funcall(bio->io, id_eof_p, 0));
}

static inline int libbin_io_remaining_bytes(libbin_io_t *bio, size_t *rem_out) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(bio->buf_str));
    *rem_out = (bio->pos >= 0 && bio->pos < eff) ? (size_t)(eff - bio->pos) : 0;
    return 1;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base) {
      *rem_out = 0;
      return 1;
    }
    ptrdiff_t eff = libbin_io_effective_end(bio, size);
    *rem_out = (bio->pos >= 0 && bio->pos < eff) ? (size_t)(eff - bio->pos) : 0;
    return 1;
  }
#endif
  if (bio->end_limit >= 0) {
    ptrdiff_t pos = libbin_io_tell(bio);
    *rem_out = (pos >= 0 && pos < bio->end_limit) ? (size_t)(bio->end_limit - pos) : 0;
    return 1;
  }
  *rem_out = 0;
  return 0;
}

static inline const char *libbin_io_read_bytes(libbin_io_t *bio, size_t cnt, VALUE *guard) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    if (cnt == 0) {
      *guard = Qnil;
      return "";
    }
    VALUE str = bio->buf_str;
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(str));
    libbin_io_check_bounds(bio->pos, eff >= 0 ? (size_t)eff : 0, cnt);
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
    if (!raw_base)
      rb_raise(eLibBinEOFError, "could not read enough data: got 0 needed %zu", cnt);
    ptrdiff_t eff = libbin_io_effective_end(bio, size);
    libbin_io_check_bounds(bio->pos, eff >= 0 ? (size_t)eff : 0, cnt);
    const void *base;
    rb_io_buffer_get_bytes_for_reading(bio->io, &base, &size);
    const char *ptr = (const char *)base + bio->pos;
    bio->pos += (ptrdiff_t)cnt;
    *guard = bio->io;
    return ptr;
  }
#endif
  libbin_io_check_generic_limit(bio, cnt);
  VALUE str = rb_funcall(bio->io, id_read, 1, ULL2NUM(cnt));
  if (NIL_P(str) || (size_t)RSTRING_LEN(str) < cnt)
    rb_raise(eLibBinEOFError,
        "could not read enough data: got %ld needed %zu",
        NIL_P(str) ? 0L : RSTRING_LEN(str), cnt);
  if (bio->non_seekable)
    bio->pos += (ptrdiff_t)cnt;
  *guard = str;
  return RSTRING_PTR(str);
}

static inline void libbin_io_skip_read(libbin_io_t *bio, size_t cnt) {
  if (cnt == 0)
    return;
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(str));
    libbin_io_check_bounds(bio->pos, eff >= 0 ? (size_t)eff : 0, cnt);
    bio->pos += (ptrdiff_t)cnt;
    bio->dirty = 1;
    return;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base)
      rb_raise(eLibBinEOFError, "could not read enough data: got 0 needed %zu", cnt);
    ptrdiff_t eff = libbin_io_effective_end(bio, size);
    libbin_io_check_bounds(bio->pos, eff >= 0 ? (size_t)eff : 0, cnt);
    bio->pos += (ptrdiff_t)cnt;
    return;
  }
#endif
  libbin_io_check_generic_limit(bio, cnt);
  size_t remaining = cnt;
  while (remaining > 0) {
    size_t chunk = remaining > 8192 ? 8192 : remaining;
    VALUE str = rb_funcall(bio->io, id_read, 1, ULL2NUM(chunk));
    long got = NIL_P(str) ? 0L : RSTRING_LEN(str);
    if ((size_t)got < chunk) {
      size_t total_got = (cnt - remaining) + (size_t)got;
      rb_raise(eLibBinEOFError,
          "could not read enough data: got %zu needed %zu",
          total_got, cnt);
    }
    if (bio->non_seekable)
      bio->pos += (ptrdiff_t)chunk;
    remaining -= chunk;
  }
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

static inline void libbin_io_reserve_output(libbin_io_t *bio, size_t cnt) {
  if (cnt == 0)
    return;
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    long cur_len = RSTRING_LEN(str);
    size_t need = (size_t)bio->pos + cnt;
#ifdef HAVE_RB_STR_CAPACITY
    if (need > rb_str_capacity(str)) {
      rb_str_modify_expand(str, (long)(need - (size_t)cur_len));
      rb_str_set_len(str, cur_len);
    }
#else
    if (need > (size_t)cur_len) {
      rb_str_modify_expand(str, (long)(need - (size_t)cur_len));
      rb_str_set_len(str, cur_len);
    }
#endif
  }
}

static inline char *libbin_io_write_reserve_direct(libbin_io_t *bio, size_t cnt) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    libbin_str_ensure_space(str, (size_t)bio->pos, cnt);
    char *dst = RSTRING_PTR(str) + bio->pos;
    bio->pos += (ptrdiff_t)cnt;
    bio->dirty = 1;
    return dst;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    size_t end_pos = 0;
    char *dst = libbin_io_buffer_prepare_write(bio->io, bio->pos, cnt, &end_pos);
    bio->pos = (ptrdiff_t)end_pos;
    return dst;
  }
#endif
  return NULL;
}

static inline void libbin_io_write_bytes(libbin_io_t *bio, const void *src, size_t cnt) {
  if (cnt == 0)
    return;
  char *dst = libbin_io_write_reserve_direct(bio, cnt);
  if (dst) {
    memcpy(dst, src, cnt);
    return;
  }
  VALUE str = rb_str_new((const char *)src, (long)cnt);
  rb_funcall(bio->io, id_write, 1, str);
  if (bio->non_seekable)
    bio->pos += (ptrdiff_t)cnt;
}

static inline void libbin_io_write_ruby_str(libbin_io_t *bio, VALUE str) {
  if (bio->kind == LIBBIN_IO_GENERIC) {
    long len = RSTRING_LEN(str);
    rb_funcall(bio->io, id_write, 1, str);
    if (bio->non_seekable)
      bio->pos += (ptrdiff_t)len;
  } else {
    libbin_io_write_bytes(bio, RSTRING_PTR(str), (size_t)RSTRING_LEN(str));
  }
}

static inline void libbin_io_write_fill(libbin_io_t *bio, uint8_t fill_byte, size_t cnt) {
  if (cnt == 0)
    return;
  char *dst = libbin_io_write_reserve_direct(bio, cnt);
  if (dst) {
    memset(dst, fill_byte, cnt);
    return;
  }
  size_t remaining = cnt;
  size_t buf_sz = remaining > 8192 ? 8192 : remaining;
  VALUE str = rb_str_buf_new((long)buf_sz);
  rb_str_set_len(str, (long)buf_sz);
  memset(RSTRING_PTR(str), fill_byte, buf_sz);
  while (remaining > 0) {
    size_t chunk = remaining > buf_sz ? buf_sz : remaining;
    if (chunk < buf_sz)
      rb_str_set_len(str, (long)chunk);
    rb_funcall(bio->io, id_write, 1, str);
    if (bio->non_seekable)
      bio->pos += (ptrdiff_t)chunk;
    remaining -= chunk;
  }
  RB_GC_GUARD(str);
}

static inline void libbin_io_write_zeros(libbin_io_t *bio, size_t cnt) {
  libbin_io_write_fill(bio, 0, cnt);
}

static inline void libbin_io_seek(libbin_io_t *bio, ptrdiff_t pos) {
  if (bio->kind != LIBBIN_IO_GENERIC && pos >= 0) {
    bio->pos = pos;
    bio->dirty = 1;
    return;
  }
  if (bio->non_seekable) {
    if (pos == bio->pos)
      return;
    if (pos < bio->pos)
      rb_raise(rb_eIOError, "cannot seek backwards on non-seekable stream (pos=%td, target=%td)", bio->pos, pos);
    size_t delta = (size_t)(pos - bio->pos);
    if (bio->writable)
      libbin_io_write_zeros(bio, delta);
    else
      libbin_io_skip_read(bio, delta);
    return;
  }
  libbin_io_sync_to_ruby(bio);
  rb_funcall(bio->io, id_seek, 1, LL2NUM(pos));
  libbin_io_sync_from_ruby(bio);
}

static inline VALUE libbin_io_read_to_eof(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(str));
    if (bio->pos < 0 || bio->pos >= eff)
      return rb_str_new("", 0);
    size_t rem = (size_t)(eff - bio->pos);
    VALUE res = rb_str_new(RSTRING_PTR(str) + bio->pos, (long)rem);
    bio->pos = eff;
    bio->dirty = 1;
    RB_GC_GUARD(str);
    return res;
  }
#ifdef LIBBIN_HAVE_IO_BUFFER
  if (bio->kind == LIBBIN_IO_BUFFER) {
    void *raw_base = NULL;
    size_t size = 0;
    rb_io_buffer_get_bytes(bio->io, &raw_base, &size);
    if (!raw_base)
      return rb_str_new("", 0);
    ptrdiff_t eff = libbin_io_effective_end(bio, size);
    if (bio->pos < 0 || bio->pos >= eff)
      return rb_str_new("", 0);
    const void *base;
    rb_io_buffer_get_bytes_for_reading(bio->io, &base, &size);
    eff = libbin_io_effective_end(bio, size);
    size_t rem = bio->pos < eff ? (size_t)(eff - bio->pos) : 0;
    VALUE res = rb_str_new((const char *)base + bio->pos, (long)rem);
    bio->pos = eff;
    return res;
  }
#endif
  if (bio->end_limit >= 0) {
    ptrdiff_t pos = libbin_io_tell(bio);
    if (pos < 0 || pos >= bio->end_limit)
      return rb_str_new("", 0);
    size_t rem = (size_t)(bio->end_limit - pos);
    VALUE str = rb_funcall(bio->io, id_read, 1, ULL2NUM(rem));
    if (NIL_P(str))
      return rb_str_new("", 0);
    if (bio->non_seekable)
      bio->pos += (ptrdiff_t)RSTRING_LEN(str);
    return str;
  }
  VALUE str = rb_funcall(bio->io, id_read, 0);
  if (NIL_P(str))
    return rb_str_new("", 0);
  if (bio->non_seekable)
    bio->pos += (ptrdiff_t)RSTRING_LEN(str);
  return str;
}

static inline VALUE libbin_io_readline_nul(libbin_io_t *bio) {
  if (bio->kind == LIBBIN_IO_STRINGIO || bio->kind == LIBBIN_IO_STRING) {
    VALUE str = bio->buf_str;
    ptrdiff_t eff = libbin_io_effective_end(bio, (size_t)RSTRING_LEN(str));
    if (bio->pos >= 0 && bio->pos < eff) {
      const char *start = RSTRING_PTR(str) + bio->pos;
      size_t rem = (size_t)(eff - bio->pos);
      const char *nul = (const char *)memchr(start, '\0', rem);
      size_t take = nul ? (size_t)(nul - start) + 1 : rem;
      VALUE res = rb_str_new(start, (long)take);
      bio->pos += (ptrdiff_t)take;
      bio->dirty = 1;
      RB_GC_GUARD(str);
      return res;
    }
    if (bio->kind == LIBBIN_IO_STRING || bio->end_limit >= 0)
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
    ptrdiff_t eff = raw_base ? libbin_io_effective_end(bio, size) : 0;
    if (!raw_base || bio->pos < 0 || bio->pos >= eff)
      rb_raise(rb_eEOFError, "end of file reached");
    const void *base;
    rb_io_buffer_get_bytes_for_reading(bio->io, &base, &size);
    eff = libbin_io_effective_end(bio, size);
    const char *start = (const char *)base + bio->pos;
    size_t rem = bio->pos < eff ? (size_t)(eff - bio->pos) : 0;
    const char *nul = (const char *)memchr(start, '\0', rem);
    size_t take = nul ? (size_t)(nul - start) + 1 : rem;
    VALUE res = rb_str_new(start, (long)take);
    bio->pos += (ptrdiff_t)take;
    return res;
  }
#endif
  if (bio->end_limit < 0 && rb_respond_to(bio->io, id_readline)) {
    VALUE res = rb_funcall(bio->io, id_readline, 1, rb_str_nul);
    if (bio->non_seekable && RB_TYPE_P(res, T_STRING))
      bio->pos += (ptrdiff_t)RSTRING_LEN(res);
    return res;
  }
  ptrdiff_t limit_rem = -1;
  if (bio->end_limit >= 0) {
    ptrdiff_t cur = libbin_io_tell(bio);
    limit_rem = bio->end_limit - cur;
    if (limit_rem <= 0)
      rb_raise(rb_eEOFError, "end of file reached");
  }
  VALUE buf = rb_str_buf_new(32);
  while (limit_rem < 0 || RSTRING_LEN(buf) < limit_rem) {
    VALUE ch = rb_funcall(bio->io, id_read, 1, INT2FIX(1));
    if (NIL_P(ch) || RSTRING_LEN(ch) == 0) {
      if (RSTRING_LEN(buf) == 0)
        rb_raise(rb_eEOFError, "end of file reached");
      break;
    }
    rb_str_buf_cat(buf, RSTRING_PTR(ch), 1);
    if (bio->non_seekable)
      bio->pos += 1;
    if (RSTRING_PTR(ch)[0] == '\0')
      break;
  }
  return buf;
}

#endif
