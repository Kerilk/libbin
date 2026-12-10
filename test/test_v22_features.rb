# frozen_string_literal: true

require 'minitest/autorun'
require 'stringio'
require 'bigdecimal'
require 'float-formats'
require 'libbin'

class TestV22Features < Minitest::Test
  def setup
    LibBin.default_endian = nil
  end

  def teardown
    LibBin.default_endian = nil
    LibBin.output = $stderr
  end

  def test_expect_with_nul_bytes_raises_validation_error
    klass = Class.new(LibBin::Structure) do
      string :magic, 4, expect: "MAG\x00".b
    end

    err = assert_raises(LibBin::ValidationError) do
      LibBin.with_output(nil) { klass.load("BAD\x00".b) }
    end
    assert_includes err.message, "BAD\\x00"
    assert_includes err.message, "MAG\\x00"
  end

  def test_class_endian_inheritance_and_overrides
    child_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :val
    end

    sub_child = Class.new(child_cls) do
      uint32 :extra
    end

    parent_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :a
      struct :inline_s do
        uint16 :x
      end
      struct :be_override do
        endian :big
        uint16 :y
      end
      field :sub, child_cls
    end

    assert_equal :little, parent_cls.endian
    assert_equal false, parent_cls.endian_big
    assert_equal :little, sub_child.endian
    assert_nil Class.new(parent_cls) { endian nil }.endian

    # All tests run cleanly regardless of fiber LibBin.default_endian
    LibBin.with_endian(:big) do
      raw = [0x1234, 0x5678, 0x9ABC, 0xDEF0].pack("S<S<S>S<")
      obj = parent_cls.load(raw)
      assert_equal 0x1234, obj.a
      assert_equal 0x5678, obj.inline_s.x
      assert_equal 0x9ABC, obj.be_override.y
      assert_equal 0xDEF0, obj.sub.val

      dumped = "".b
      parent_cls.dump(obj, dumped)
      assert_equal raw, dumped

      # Explicit endian: :big on top-level load stays honored for child non-overridden structs,
      # while be_override still enforces endian :big
      cobj = child_cls.load([0x1234].pack("S>"), endian: :big)
      assert_equal 0x1234, cobj.val

      # convert honors output_endian argument when endianness isn't forced
      out_be = "".b
      converted = child_cls.convert([0x1234].pack("S<"), out_be, output_endian: :big)
      assert_equal 0x1234, converted.val
      assert_equal [0x1234].pack("S>"), out_be
    end
  end

  def test_enum_decode_encode_and_enum_bitfields
    color_enum = Class.new(LibBin::Enum) do
      self.map = { red: 1, green: 2, blue: 3 }
    end
    signed_enum = Class.new(LibBin::Enum) do
      self.map = { neg_two: -2, zero: 0, one: 1 }
    end

    assert_equal :green, color_enum.decode(2)
    assert_equal 99, color_enum.decode(99)
    assert_equal 3, color_enum.encode(:blue)
    assert_equal 42, color_enum.encode(42)

    pkt_cls = Class.new(LibBin::Structure) do
      endian :little
      bitfield :flags, :uint16, {
        color: [3, color_enum],
        flag: :bool,
        delta: { bits: 4, signed: true, enum: signed_enum },
        tag: { bits: 8, enum: color_enum }
      }
    end

    # Generic fallback path subclass (custom accessor disables fast compile)
    generic_bf_fallback = Class.new(LibBin::Bitfield) do
      self.type = :uint16_le
      self.bit_order = :msb
      self.map = {
        color: [3, color_enum],
        flag: :bool,
        mode: { bits: 4, enum: color_enum },
        pad: 8
      }
      alias_method :orig_color=, :color=
      def color=(v)
        @hooked = true
        self.orig_color = v
      end
    end

    raw_val = 2 | (1 << 3) | ((-2 & 0xF) << 4) | (77 << 8)
    pkt = pkt_cls.load([raw_val].pack("S<"))
    assert_equal :green, pkt.flags.color
    assert_equal true, pkt.flags.flag?
    assert_equal :neg_two, pkt.flags.delta
    assert_equal 77, pkt.flags.tag

    out = "".b
    pkt_cls.dump(pkt, out)
    assert_equal [raw_val].pack("S<"), out

    conv_out = "".b
    pkt_cls.convert([raw_val].pack("S<"), conv_out, input_endian: :little, output_endian: :big)
    assert_equal [raw_val].pack("S>"), conv_out

    # Verify generic fallback + MSB ordering
    msb_raw = (1 << 13) | (1 << 12) | (3 << 8) | 0x2A
    loaded_gen = generic_bf_fallback.load([msb_raw].pack("S<"), endian: :little)
    assert_equal :red, loaded_gen.color
    assert_equal true, loaded_gen.flag?
    assert_equal :blue, loaded_gen.mode
    assert_equal 0x2A, loaded_gen.pad
    gen_out = "".b
    generic_bf_fallback.dump(loaded_gen, gen_out, endian: :little)
    assert_equal [msb_raw].pack("S<"), gen_out
  end

  def test_structure_load_offset_and_limit_across_inputs
    rel_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :rel_off
      uint16 :head
      uint16 :target, offset: :rel_off, relative_offset: true
    end

    eof_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :items, count: :eof
    end

    # Padded front/back buffer
    buf = ("\xAA\xBB\xCC\xDD".b + [6, 0x1111, 0x2222, 0x3333].pack("S<S<S<S<") + "\xEE\xFF".b)
    [
      buf,
      StringIO.new(buf),
      IO::Buffer.for(buf)
    ].each do |input|
      obj = rel_cls.load(input, offset: 4, limit: 8)
      assert_equal 6, obj.rel_off
      assert_equal 0x1111, obj.head
      assert_equal 0x3333, obj.target

      err_eof = assert_raises(LibBin::EOFError) do
        LibBin.with_output(nil) { eof_cls.load(input, offset: 4, limit: 3) }
      end
      assert_kind_of LibBin::EOFError, err_eof

      seq = eof_cls.load(input, offset: 4, limit: 8)
      assert_equal [6, 0x1111, 0x2222, 0x3333], seq.items
    end
  end

  def test_count_eof_and_align_and_infinite_loop_guard
    elem_cls = Class.new(LibBin::Structure) do
      endian :little
      uint8 :tag
      uint16 :val
    end

    list_cls = Class.new(LibBin::Structure) do
      endian :little
      field :entries, elem_cls, count: :eof
    end

    aligned_seq = Class.new(LibBin::Structure) do
      endian :little
      uint16 :vals, count: :eof, sequence: true, align: 4
    end

    zero_cls = Class.new(LibBin::Structure) do
      uint8 :absent, condition: proc { false }
    end
    zero_list = Class.new(LibBin::Structure) do
      field :items, zero_cls, count: :eof
    end

    raw = [1, 100, 2, 200].pack("CS<CS<")
    obj = list_cls.load(raw)
    assert_equal [[1, 100], [2, 200]], obj.entries.map { |e| [e.tag, e.val] }
    assert_equal 0..5, obj.__shape.entries.range

    dumped = "".b
    list_cls.dump(obj, dumped)
    assert_equal raw, dumped

    conv = "".b
    list_cls.convert(raw, conv, input_endian: :little, output_endian: :big)
    assert_equal [1, 100, 2, 200].pack("CS>CS>"), conv

    # Trailing 2 bytes of padding at 4-byte boundary must terminate cleanly without EOFError
    padded_raw = [0x1111, 0, 0x2222, 0].pack("S<S<S<S<").byteslice(0, 10)
    aobj = aligned_seq.load(padded_raw)
    assert_equal [0x1111, 0x2222], aobj.vals

    assert_raises(LibBin::Error) do
      LibBin.with_output(nil) { zero_list.load("\x01\x02".b) }
    end
  end

  def test_string_and_zstring_eof
    s_cls = Class.new(LibBin::Structure) { string :body, :eof }
    z_cls = Class.new(LibBin::Structure) { zstring :name, :eof }

    assert_equal "hello\x00world".b, s_cls.load("hello\x00world".b).body
    assert_equal "hello", z_cls.load("hello\x00trailing".b).name
    assert_equal "no_nul", z_cls.load("no_nul".b).name
    assert_equal "", z_cls.load("".b).name
    assert_equal "", s_cls.load("".b).body

    out = "".b
    s_cls.dump(s_cls.load("abc".b), out)
    assert_equal "abc".b, out

    zout = "".b
    z_cls.dump(z_cls.load("abc\x00xyz".b), zout)
    assert_equal "abc", zout
    assert_equal "abc", z_cls.load(zout).name
  end

  def test_byte_size_window_load_dump_convert_shape_and_restore
    inner_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :nums, count: :eof
    end

    short_cls = Class.new(LibBin::Structure) do
      endian :little
      uint8 :first
      zstring :label
    end

    pkt_cls = Class.new(LibBin::Structure) do
      endian :little
      uint16 :win_size
      field :list, inner_cls, byte_size: :win_size
      field :padded, short_cls, byte_size: 8
      uint32 :tail
    end

    raw = [4, 0x1111, 0x2222].pack("S<S<S<") + ([7].pack("C") + "hi\x00\xAA\xBB\xCC\xDD".b) + [0xDEADBEEF].pack("L<")

    pkt = pkt_cls.load(raw)
    assert_equal [0x1111, 0x2222], pkt.list.nums
    assert_equal 7, pkt.padded.first
    assert_equal "hi", pkt.padded.label
    assert_equal 0xDEADBEEF, pkt.tail

    # Shape reflects total byte_size even for short_cls
    shape = pkt.__shape
    assert_equal 18, pkt.__size
    assert_equal 14..17, shape.tail.range

    # Convert copies remaining trailing bytes inside byte_size window
    conv = "".b
    pkt_cls.convert(raw, conv, input_endian: :little, output_endian: :little)
    assert_equal raw, conv

    # Dump zero-pads underfilled byte_size window
    dumped = "".b
    pkt_cls.dump(pkt, dumped)
    expected_dump = [4, 0x1111, 0x2222].pack("S<S<S<") + ([7].pack("C") + "hi\x00\x00\x00\x00\x00".b) + [0xDEADBEEF].pack("L<")
    assert_equal expected_dump, dumped

    # Overflow raises LibBin::Error
    over_cls = Class.new(LibBin::Structure) do
      uint32 :too_big, byte_size: 2
    end
    assert_raises(LibBin::Error) do
      LibBin.with_output(nil) { over_cls.load("\x01\x02\x03\x04".b) }
    end

    # Exception inside byte_size restores end_limit for sibling/outer stream
    recover_cls = Class.new(LibBin::Structure) do
      endian :little
      uint8 :a, byte_size: 2, expect: 99
    end
    sio = StringIO.new("\x01\x02\x03\x04\x05".b)
    assert_raises(LibBin::ValidationError) do
      LibBin.with_output(nil) { recover_cls.load(sio) }
    end
    # Ensure following read isn't stuck at end_limit=2 if using same IO
    sio.seek(0)
    assert_equal 0x0504030201 & 0xFFFFFFFF, LibBin::Structure::UInt32_LE.load(sio)
  end

  def test_borland48_float80_float128_and_cross_check_float_formats
    rec_cls = Class.new(LibBin::Structure) do
      endian :little
      borland48 :b48
      borland48_be :b48_be
      float80 :f80
      float80_be :f80_be
      float128 :f128
      float128_be :f128_be
      float80 :vec80, length: 2
    end

    assert_equal 6, LibBin::Structure::Borland48.size
    assert_equal 2, LibBin::Structure::Borland48.align
    assert_equal 10, LibBin::Structure::Float80.size
    assert_equal 2, LibBin::Structure::Float80.align
    assert_equal 16, LibBin::Structure::Float128.size
    assert_equal 16, LibBin::Structure::Float128.align

    [0.0, 1.0, -1.5, 3.1415925, 1e-10, -1e10, 42.625].each do |v|
      raw = Flt::BORLAND48.from(v).to_bytes.bytes.pack("C*")
      dumped = "".b
      LibBin::Structure::Borland48_LE.dump(v, dumped)
      assert_equal raw, dumped
      loaded = LibBin::Structure::Borland48_LE.load(raw)
      if v == 0.0
        assert_equal 0.0, loaded
      else
        assert_in_delta Flt::BORLAND48.from_bytes(raw).to(Float), loaded, v.abs * 1e-11
      end

      raw_be = raw.reverse
      dumped_be = "".b
      LibBin::Structure::Borland48_BE.dump(v, dumped_be)
      assert_equal raw_be, dumped_be
      loaded_be = LibBin::Structure::Borland48_BE.load(raw_be)
      assert_equal loaded, loaded_be
    end

    assert_equal [0, 0, 0, 0, 0, 0, 0, 0xC0, 0xFF, 0x3F].pack("C10"),
                 (+"").b.tap { |b| LibBin::Structure::Float80_LE.dump(BigDecimal("1.5"), b) }
    assert_equal [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0xFF, 0x3F].pack("C16"),
                 (+"").b.tap { |b| LibBin::Structure::Float128_LE.dump(BigDecimal("1.5"), b) }

    %w[0 -0 1 -1 1.5 -3.125 0.1 1e-300 1e300].each do |s|
      bd = BigDecimal(s)
      [
        [LibBin::Structure::Float80_LE, LibBin::Structure::Float80_BE],
        [LibBin::Structure::Float128_LE, LibBin::Structure::Float128_BE]
      ].each do |le_cls, be_cls|
        dumped_le = "".b
        le_cls.dump(bd, dumped_le)
        decoded_le = le_cls.load(dumped_le)
        assert_kind_of BigDecimal, decoded_le
        reencoded_le = "".b
        le_cls.dump(decoded_le, reencoded_le)
        assert_equal dumped_le, reencoded_le, "#{le_cls} LE roundtrip mismatch for #{s}"

        dumped_be = "".b
        be_cls.dump(bd, dumped_be)
        assert_equal dumped_le.reverse, dumped_be, "#{be_cls} BE byte-order mismatch for #{s}"
        assert_equal decoded_le, be_cls.load(dumped_be)
      end

      if BigDecimal.method_defined?(:precs)
        assert_equal Flt::IEEE_binary80.from(bd).to_bytes.bytes.pack("C*"),
                     (+"").b.tap { |b| LibBin::Structure::Float80_LE.dump(bd, b) }
        assert_equal Flt::IEEE_binary80_BE.from(bd).to_bytes.bytes.pack("C*"),
                     (+"").b.tap { |b| LibBin::Structure::Float80_BE.dump(bd, b) }
        assert_equal Flt::IEEE_binary128.from(bd).to_bytes.bytes.pack("C*"),
                     (+"").b.tap { |b| LibBin::Structure::Float128_LE.dump(bd, b) }
        assert_equal Flt::IEEE_binary128_BE.from(bd).to_bytes.bytes.pack("C*"),
                     (+"").b.tap { |b| LibBin::Structure::Float128_BE.dump(bd, b) }
      end
    end

    # Extreme exponents & subnormals beyond float-formats' Ruby 3.2 support
    %w[1e-4932 1e4932 1e-4950 -1e-4945].each do |s|
      bd = BigDecimal(s)
      [LibBin::Structure::Float80_LE, LibBin::Structure::Float80_BE,
       LibBin::Structure::Float128_LE, LibBin::Structure::Float128_BE].each do |cls|
        raw_ext = "".b
        cls.dump(bd, raw_ext)
        dec = cls.load(raw_ext)
        reenc = "".b
        cls.dump(dec, reenc)
        assert_equal raw_ext, reenc, "Extreme exponent roundtrip mismatch for #{cls} #{s}"
      end
    end

    # Special IEEE values: Inf, -Inf, NaN, -0, subnormal
    [
      [LibBin::Structure::Float80, LibBin::Structure::Float80_LE, LibBin::Structure::Float80_BE],
      [LibBin::Structure::Float128, LibBin::Structure::Float128_LE, LibBin::Structure::Float128_BE]
    ].each do |gen_cls, le_cls, be_cls|
      pos_inf = BigDecimal("Infinity")
      neg_inf = BigDecimal("-Infinity")
      nan_val = BigDecimal("NaN")
      neg_zero = BigDecimal("-0")

      raw_pi = "".b; le_cls.dump(pos_inf, raw_pi)
      raw_ni = "".b; le_cls.dump(neg_inf, raw_ni)
      raw_nan = "".b; le_cls.dump(nan_val, raw_nan)
      raw_nz = "".b; le_cls.dump(neg_zero, raw_nz)

      assert_equal 1, le_cls.load(raw_pi).infinite?
      assert_equal(-1, le_cls.load(raw_ni).infinite?)
      assert le_cls.load(raw_nan).nan?
      loaded_nz = le_cls.load(raw_nz)
      assert loaded_nz.zero?
      assert_operator loaded_nz.sign, :<, 0

      # BE convert round-trip
      conv_be = "".b
      gen_cls.convert(raw_ni, conv_be, input_endian: :little, output_endian: :big)
      assert_equal(-1, be_cls.load(conv_be).infinite?)
    end

    # Structure full round-trip with vectors and endianness across String, StringIO, IO::Buffer
    obj = rec_cls.new
    obj.b48 = 1.5
    obj.b48_be = -2.25
    obj.f80 = BigDecimal("3.5")
    obj.f80_be = BigDecimal("-7.25")
    obj.f128 = BigDecimal("12.125")
    obj.f128_be = BigDecimal("-0.0625")
    obj.vec80 = [BigDecimal("1.25"), BigDecimal("2.5")]

    raw_rec = "".b
    rec_cls.dump(obj, raw_rec)
    assert_equal 6 + 6 + 10 + 10 + 16 + 16 + 20, raw_rec.bytesize
    assert_equal 84, obj.__size

    [raw_rec, StringIO.new(raw_rec), IO::Buffer.for(raw_rec)].each do |input|
      loaded = rec_cls.load(input)
      assert_equal 1.5, loaded.b48
      assert_equal(-2.25, loaded.b48_be)
      assert_equal BigDecimal("3.5"), loaded.f80
      assert_equal BigDecimal("-7.25"), loaded.f80_be
      assert_equal BigDecimal("12.125"), loaded.f128
      assert_equal BigDecimal("-0.0625"), loaded.f128_be
      assert_equal [BigDecimal("1.25"), BigDecimal("2.5")], loaded.vec80
    end
  end
end
