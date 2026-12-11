require_relative 'helper'

class LibBinRubyFixesTest < Minitest::Test
  def test_bitfield_remainder_setter
    partial = Class.new(LibBin::Bitfield) do
      self.type = :uint32
      self.map = { a: 8, b: 16 }
    end
    full = Class.new(LibBin::Bitfield) do
      self.type = :uint16
      self.map = { a: 4, b: 12 }
    end

    p_bf = partial.new
    p_bf.__remainder = 0xabcdef12
    assert_equal(0xab000000, p_bf.__remainder)
    p_bf.__remainder = 0
    assert_equal(0, p_bf.__remainder)

    f_bf = full.new
    f_bf.__remainder = 0xffff
    assert_equal(0, f_bf.__remainder)
  end

  def test_signed_bitfield_mutation_and_dump_round_trip
    klass = Class.new(LibBin::Structure) do
      bitfield :full16, :int16, { a: 2, b: 3, c: 11 }
      bitfield :part32, :int32, { a: 24 }
    end

    # Raw input has MSB set on both fields (negative signed integers)
    raw = [0b10001001011_011_11, 0xff812345].pack("S<L<")
    s = klass.load(StringIO.new(raw), endian: :little)
    assert_equal(0, s.full16.__remainder)
    assert_equal(0xff000000, s.part32.__remainder)

    # Mutate from negative to positive and dump cleanly
    s.full16.a = 1
    s.full16.b = 1
    s.full16.c = 1
    s.part32.a = 0x123456
    s.part32.__remainder = 0x12000000

    out = StringIO.new.binmode
    klass.dump(s, out, endian: :little)
    s2 = klass.load(StringIO.new(out.string), endian: :little)
    assert_equal(1, s2.full16.a)
    assert_equal(1, s2.full16.b)
    assert_equal(1, s2.full16.c)
    assert_equal(0x123456, s2.part32.a)
    assert_equal(0x12000000, s2.part32.__remainder)

    # Mutate back to negative (MSB = 1) and verify NUM2SHORT/NUM2INT accept it
    s2.full16.c = -1
    s2.part32.__remainder = 0xfe000000
    out2 = StringIO.new.binmode
    klass.dump(s2, out2, endian: :little)
    s3 = klass.load(StringIO.new(out2.string), endian: :little)
    assert_equal(-1, s3.full16.c)
    assert_equal(0xfe000000, s3.part32.__remainder)
  end

  def test_always_align_and_alignment_validation
    unaligned = Class.new(LibBin::Structure) do
      uint16 :a
      always_align true
    end
    assert_equal(0, unaligned.always_align)
    assert_equal(0, unaligned.align)

    legacy = Class.new(LibBin::Structure) do
      uint32 :a, align: true
      set_always_align(true)
    end
    assert_equal(4, legacy.always_align)

    [0, -4, 3, 6].each do |bad|
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { always_align(bad) }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { set_always_align(bad) }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { uint32 :a, align: bad }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { string :s, 4, align: bad }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { field :a, LibBin::Structure::UInt32, align: bad }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { enum :e, :uint32, { A: 1 }, align: bad }
      end
      assert_raises(RuntimeError) do
        Class.new(LibBin::Structure) { bitfield :b, :uint32, { a: 4 }, align: bad }
      end
    end
  end

  def test_structure_inheritance_preserves_parent_fields
    base = Class.new(LibBin::Structure) do
      uint16 :version
      uint16 :flags
    end
    child = Class.new(base) do
      uint32 :payload
    end

    assert_equal([:version, :flags], base.fields.map(&:name))
    assert_equal([:version, :flags, :payload], child.fields.map(&:name))

    raw = [2, 7, 0x12345678].pack("vvV")
    obj = child.load(StringIO.new(raw), endian: :little)
    assert_equal(2, obj.version)
    assert_equal(7, obj.flags)
    assert_equal(0x12345678, obj.payload)

    out = StringIO.new.binmode
    child.dump(obj, out, endian: :little)
    assert_equal(raw, out.string)
  end

  def test_enum_and_bitfield_defaults_and_invalid_size
    e = Class.new(LibBin::Enum)
    assert_equal(LibBin::Int32, e.type)
    assert_equal(true, e.signed)

    b = Class.new(LibBin::Bitfield)
    assert_equal(LibBin::UInt32, b.type)
    assert_equal(false, b.signed)

    err_e = assert_raises(ArgumentError) { e.type = :uint24 }
    assert_match(/unknown LibBin type symbol|unsupported enum type/, err_e.message)

    err_b = assert_raises(ArgumentError) { b.type = :uint24 }
    assert_match(/unknown LibBin type symbol|unsupported bitfield type/, err_b.message)
  end

  def test_data_shape_respond_to_missing
    klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint16 :b, condition: proc { false }
    end

    s = klass.load(StringIO.new([42].pack("v")), endian: :little)
    shape = s.__shape
    assert(shape.respond_to?(:a))
    assert(shape.respond_to?(:b))
    assert_nil(shape.b)
    refute(shape.respond_to?(:nonexistent))
  end

  def test_structure_size_with_length
    elem = Class.new(LibBin::Structure) do
      uint16 :x
      uint16 :y
    end

    arr = 3.times.map { |i| e = elem.new; e.x = i; e.y = i + 1; e }
    assert_equal(4, elem.size(arr[0]))
    assert_equal(12, elem.size(arr, previous_offset: 0, length: arr.length))
    assert_equal(8, elem.size(arr, previous_offset: 16, length: 2))
    assert_equal(0, elem.size([], previous_offset: 0, length: 0))
  end

  def test_bitfield_custom_accessor_fallback
    klass = Class.new(LibBin::Bitfield) do
      type :uint16
      map a: 8, b: 8
      remove_method :a=, :b
      define_method(:a=) do |v|
        @a = v * 2
      end
      define_method(:b) do
        @b + 1
      end
    end

    bf = klass.load([0x0503].pack("v"), endian: :little)
    assert_equal(6, bf.a)
    assert_equal(6, bf.b)
    out = "".b
    klass.dump(bf, out, endian: :little)
    assert_equal([0x0606].pack("v"), out)
  end
end
