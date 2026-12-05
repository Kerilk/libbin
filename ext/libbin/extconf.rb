require 'mkmf'

have_func('rb_str_capacity', 'ruby.h')
if have_header('ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes', 'ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes_for_reading', 'ruby/io/buffer.h')
  have_func('rb_io_buffer_get_bytes_for_writing', 'ruby/io/buffer.h')
end

create_makefile("libbin_c")
