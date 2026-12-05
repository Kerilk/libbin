require 'mkmf'

have_func('rb_str_capacity', 'ruby.h')
have_func('rb_gc_mark_movable', 'ruby.h')
have_func('rb_gc_location', 'ruby.h')
have_func('rb_ext_ractor_safe', 'ruby.h')
if have_header('ruby/ractor.h')
  have_func('rb_ractor_make_shareable', %w[ruby.h ruby/ractor.h])
  have_func('rb_ractor_shareable_p', %w[ruby.h ruby/ractor.h])
  have_func('rb_ractor_local_storage_value_newkey', %w[ruby.h ruby/ractor.h])
end
if have_header('ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes', 'ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes_for_reading', 'ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes_for_writing', 'ruby/io/buffer.h')
end

create_makefile("libbin_c")
