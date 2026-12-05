[ '../lib', 'lib', '../ext/libbin', 'ext/libbin' ].each { |d| $:.unshift(d) if File::directory?(d) }
require 'minitest/autorun'
require 'libbin'
require 'stringio'

class LibBinCSafetyTest < Minitest::Test
  def silence_output
    old = LibBin.output
    LibBin.output = nil
    yield
  ensure
    LibBin.output = old
  end

  def test_fixed_string_eof_raises_instead_of_crashing
    klass = Class.new(LibBin::Structure) do
      string :tag, 8
    end

    silence_output do
      assert_raises(RuntimeError) { klass.load(StringIO.new("".b)) }
      assert_raises(RuntimeError) { klass.load(StringIO.new("abc".b)) }
      assert_raises(RuntimeError) { klass.convert(StringIO.new("".b), StringIO.new("".b)) }
      assert_raises(RuntimeError) { klass.convert(StringIO.new("abc".b), StringIO.new("".b)) }
    end
  end

  def test_dump_and_shape_type_checks_avoid_segfaults
    str_struct = Class.new(LibBin::Structure) do
      string :s, 4
    end
    unterm_struct = Class.new(LibBin::Structure) do
      string :s
    end
    vec_struct = Class.new(LibBin::Structure) do
      uint16 :v, length: 3
    end
    cnt_struct = Class.new(LibBin::Structure) do
      uint16 :v, count: 3
    end

    silence_output do
      assert_raises(TypeError) { str_struct.dump(str_struct.new, StringIO.new.binmode) }
      assert_raises(TypeError) { unterm_struct.new.__shape }
      assert_raises(TypeError) { vec_struct.dump(vec_struct.new, StringIO.new.binmode) }
      assert_raises(TypeError) { cnt_struct.dump(cnt_struct.new, StringIO.new.binmode) }
      assert_raises(TypeError) { cnt_struct.new.__shape }

      short = vec_struct.new
      short.v = [1]
      assert_raises(ArgumentError) { vec_struct.dump(short, StringIO.new.binmode) }
    end
  end

  def test_convert_does_not_mutate_frozen_or_shared_input_buffer
    frozen_io = Class.new do
      def initialize(bytes)
        @bytes = bytes.dup.freeze
        @pos = 0
      end

      def tell
        @pos
      end

      def seek(pos)
        @pos = pos
      end

      def read(n)
        slice = @bytes.byteslice(@pos, n).freeze
        @pos += slice ? slice.bytesize : 0
        slice
      end
    end

    klass = Class.new(LibBin::Structure) do
      uint32 :a
      uint16 :b, length: 2
    end

    raw_be = [0x01020304, 0x0506, 0x0708].pack("Nnn").freeze
    io = frozen_io.new(raw_be)
    out = StringIO.new.binmode

    s = klass.convert(io, out, true, false)
    assert_equal(0x01020304, s.a)
    assert_equal([0x0506, 0x0708], s.b)
    assert_equal([0x01020304, 0x0506, 0x0708].pack("Vvv"), out.string)
    # Input buffer must remain completely unmodified
    assert_equal([0x01020304, 0x0506, 0x0708].pack("Nnn"), raw_be)
  end

  def test_negative_length_and_count_raise_argument_error
    neg_len = Class.new(LibBin::Structure) do
      int32 :n
      uint16 :arr, length: 'n'
    end
    neg_cnt = Class.new(LibBin::Structure) do
      int32 :n
      uint16 :arr, count: 'n'
    end
    neg_str = Class.new(LibBin::Structure) do
      int32 :n
      string :s, 'n'
    end

    silence_output do
      [neg_len, neg_cnt, neg_str].each do |k|
        assert_raises(ArgumentError) { k.load(StringIO.new([-1].pack("l<")), false) }
      end
      assert_raises(ArgumentError) { LibBin::Structure::UInt16.size(nil, 0, nil, nil, -1) }
      assert_raises(ArgumentError) { LibBin::Structure::UInt16.shape(nil, 0, nil, nil, LibBin::DataShape, -1) }
    end
  end

  def test_initialize_sets_value_to_nil_and_exceptions_unset_state
    klass = Class.new(LibBin::Structure) do
      uint32 :magic, expect: 0x12345678
      uint32 :rest
    end

    obj = klass.new
    assert_nil(obj.__value)
    assert_nil(obj.__input)
    assert_nil(obj.__output)

    silence_output do
      io = StringIO.new([0xdeadbeef, 0].pack("V2"))
      assert_raises(RuntimeError) { obj.__load(io, false) }
    end
    assert_nil(obj.__input)
    assert_nil(obj.__parent)
    assert_nil(obj.__iterator)
    assert_nil(obj.__value)

    silence_output do
      obj.magic = 0xdeadbeef
      out = StringIO.new.binmode
      assert_raises(RuntimeError) { obj.__dump(out, false) }
    end
    assert_nil(obj.__output)
    assert_nil(obj.__iterator)
    assert_nil(obj.__value)
  end

  def test_structure_vector_shape_advances_offsets
    elem = Class.new(LibBin::Structure) do
      uint16 :x
    end
    container = Class.new(LibBin::Structure) do
      uint32 :header
      field :items, elem, length: 4
      uint32 :trailer
    end

    raw = [1, 10, 20, 30, 40, 2].pack("VvvvvV")
    s = container.load(StringIO.new(raw), false)
    shape = s.__shape

    assert_equal(16, shape.size)
    assert_equal(0, shape.header.first)
    assert_equal(3, shape.header.last)
    assert_equal(4, shape.items.first)
    assert_equal(11, shape.items.last)
    assert_equal(8, shape.items.size)
    assert_equal([4, 6, 8, 10], shape.items.members.map(&:first))
    assert_equal([5, 7, 9, 11], shape.items.members.map(&:last))
    assert_equal(12, shape.trailer.first)
    assert_equal(15, shape.trailer.last)
  end

  def test_dump_and_shape_honor_dynamic_count
    klass = Class.new(LibBin::Structure) do
      uint8 :n
      uint16 :vals, count: 'n'
    end

    s = klass.load(StringIO.new([3, 10, 20, 30].pack("Cvvv")), false)
    assert_equal([10, 20, 30], s.vals)

    # Shrinking n should dump and shape only n elements
    s.n = 2
    out = StringIO.new.binmode
    klass.dump(s, out, false)
    assert_equal([2, 10, 20].pack("Cvv"), out.string)
    assert_equal(5, s.__size)

    # Growing n past vals.length should raise ArgumentError
    s.n = 5
    silence_output do
      assert_raises(ArgumentError) { klass.dump(s, StringIO.new.binmode, false) }
      assert_raises(ArgumentError) { s.__shape }
    end
  end

  def test_string_expressions_preserve_ruby_ranges
    child = Class.new(LibBin::Structure) do
      uint8 :vals, length: '..\\counts[0..1].sum'
    end
    parent = Class.new(LibBin::Structure) do
      uint8 :counts, length: 3
      field :child, child
    end

    raw = [2, 3, 99, 10, 20, 30, 40, 50].pack("C*")
    s = parent.load(StringIO.new(raw), false)
    assert_equal([2, 3, 99], s.counts)
    assert_equal([10, 20, 30, 40, 50], s.child.vals)
  end

  def test_int8_and_uint8_bounds_checking
    [-128, 0, 127].each do |v|
      out = StringIO.new.binmode
      LibBin::Structure::Int8.dump(v, out)
      assert_equal(v, LibBin::Structure::Int8.load(StringIO.new(out.string)))
    end

    [-129, 128, 1000, -1000, 1 << 80].each do |v|
      assert_raises(RangeError) { LibBin::Structure::Int8.dump(v, StringIO.new.binmode) }
    end

    [0, 127, 255].each do |v|
      out = StringIO.new.binmode
      LibBin::Structure::UInt8.dump(v, out)
      assert_equal(v, LibBin::Structure::UInt8.load(StringIO.new(out.string)))
    end

    # Negative values down to INT8_MIN match Ruby NUM2USHORT/NUM2UINT two's-complement convention
    [-1, -128].each do |v|
      out = StringIO.new.binmode
      LibBin::Structure::UInt8.dump(v, out)
      assert_equal(v & 0xff, LibBin::Structure::UInt8.load(StringIO.new(out.string)))
    end

    [-129, 256, 1000, -1000, 1 << 80].each do |v|
      assert_raises(RangeError) { LibBin::Structure::UInt8.dump(v, StringIO.new.binmode) }
    end
  end

  def test_string_expressions_not_shadowed_by_field_helper_locals
    # Field names matching Structure.field / scalar helper parameter names
    # (count, length, offset, type, condition, align, name, size, etc.)
    # must resolve to the structure's field readers rather than helper locals.
    klass = Class.new(LibBin::Structure) do
      uint8 :count
      uint8 :length
      uint8 :offset
      uint8 :type
      uint8 :condition
      uint8 :align
      uint8 :by_count, length: 'count'
      uint8 :by_length, count: 'length'
      field :dynamic_type, 'type == 1 ? UInt16 : UInt8', condition: 'condition != 0'
      uint8 :at_offset, offset: 'offset', condition: 'align > 0'
    end

    # Bytes: count=2, length=3, offset=15, type=1, condition=1, align=1,
    #        by_count=[10, 20], by_length=[30, 40, 50],
    #        dynamic_type=0x1234 (2 bytes at offsets 11..12),
    #        2 pad bytes (13..14), at_offset=99 (at offset 15)
    raw = [2, 3, 15, 1, 1, 1, 10, 20, 30, 40, 50].pack("C*") +
          [0x1234].pack("v") + "\x00\x00".b + [99].pack("C")
    s = klass.load(StringIO.new(raw, "rb"), false)

    assert_equal(2, s.count)
    assert_equal(3, s.length)
    assert_equal(15, s.offset)
    assert_equal([10, 20], s.by_count)
    assert_equal([30, 40, 50], s.by_length)
    assert_equal(0x1234, s.dynamic_type)
    assert_equal(99, s.at_offset)

    out = StringIO.new("".b, "wb")
    klass.dump(s, out, false)
    assert_equal(raw, out.string)
  end
end
