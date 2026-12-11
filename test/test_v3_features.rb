require_relative 'helper'
require 'objspace'
require 'tempfile'

class LibBinV3FeaturesTest < Minitest::Test
  # ---------------------------------------------------------------------------
  # 1. Endianness API (v3 breaking removal of LibBin.big / big= / default_big?)
  # ---------------------------------------------------------------------------
  def test_endianness_api_and_removed_legacy_methods
    assert_equal(:little, LibBin.default_endian)
    assert_equal(:little, LibBin.resolve_endian)
    assert_equal(:little, LibBin.resolve_endian(nil))
    assert_equal(:little, LibBin.resolve_endian(:little))
    assert_equal(:big, LibBin.resolve_endian(:big))

    assert_raises(ArgumentError) { LibBin.resolve_endian(:middle) }
    assert_raises(ArgumentError) { LibBin.resolve_endian(true) }
    assert_raises(ArgumentError) { LibBin.default_endian = :invalid }
    assert_raises(ArgumentError) { LibBin.with_endian(:invalid) {} }

    assert_equal(false, LibBin.respond_to?(:big))
    assert_equal(false, LibBin.respond_to?(:big=))
    assert_equal(false, LibBin.respond_to?(:default_big?))
    assert_equal(false, LibBin.respond_to?(:resolve_endian_big))
    assert_equal(false, LibBin::Structure.respond_to?(:endian_big))
    assert_equal(false, LibBin::Structure.respond_to?(:set_always_align))

    assert_equal(false, LibBin::Structure.method_defined?(:__input_big))
    assert_equal(false, LibBin::Structure.method_defined?(:__input_big=))
    assert_equal(false, LibBin::Structure.method_defined?(:__output_big))
    assert_equal(false, LibBin::Structure.method_defined?(:__output_big=))
    assert_equal(true, LibBin::Structure.method_defined?(:__input_endian))
    assert_equal(true, LibBin::Structure.method_defined?(:__output_endian))

    LibBin.with_endian(:big) do
      assert_equal(:big, LibBin.default_endian)
      assert_equal(:big, LibBin.resolve_endian(nil))
      assert_equal(0x12345678, LibBin::UInt32.load("\x12\x34\x56\x78".b))

      LibBin.with_endian(:little) do
        assert_equal(:little, LibBin.default_endian)
        assert_equal(0x78563412, LibBin::UInt32.load("\x12\x34\x56\x78".b))
      end

      assert_equal(:big, LibBin.default_endian)
    end
    assert_equal(:little, LibBin.default_endian)

    # __set_*_state accept :little/:big/:nil keywords, respect class-level endian,
    # expose __input_endian/__output_endian, and reject booleans
    big_cls = Class.new(LibBin::Structure) do
      endian :big
      uint16 :v
    end
    st = big_cls.new
    assert_raises(ArgumentError) { st.__set_load_state("\x00\x01".b, endian: true) }
    assert_raises(ArgumentError) { st.__set_dump_state("".b, endian: false) }
    assert_raises(ArgumentError) { st.__set_convert_state("\x00\x01".b, "".b, input_endian: true) }
    assert_raises(ArgumentError) { st.__input_endian = true }
    assert_raises(ArgumentError) { st.__output_endian = false }

    st.__set_load_state("\x01\x02".b)
    assert_equal(:big, st.__input_endian)
    st.__unset_load_state
    assert_nil(st.__input_endian)

    out_buf = "".b
    st.__set_dump_state(out_buf)
    assert_equal(:big, st.__output_endian)
    st.__unset_dump_state
    assert_nil(st.__output_endian)

    st.__set_convert_state("\x01\x02".b, "".b)
    assert_equal(:big, st.__input_endian)
    assert_equal(:little, st.__output_endian)
    st.__unset_convert_state
    assert_nil(st.__input_endian)
    assert_nil(st.__output_endian)

    st.__set_size_state(previous_offset: 12, parent: nil, index: 3)
    assert_equal(12, st.__position)
    assert_equal(3, st.__index)
    st.__unset_size_state
    assert_nil(st.__position)
    assert_nil(st.__index)

    # Union with class-level endian respects it when endian: is omitted
    big_union = Class.new(LibBin::Union) do
      endian :big
      uint16 :u
    end
    u_inst = big_union.load([0x1234].pack("n"))
    assert_equal(0x1234, u_inst.u)
    u_out = "".b
    big_union.dump(u_inst, u_out)
    assert_equal([0x1234].pack("n"), u_out)

    begin
      LibBin.default_endian = :big
      assert_equal(:big, LibBin.default_endian)
    ensure
      LibBin.default_endian = :little
    end
  end

  # ---------------------------------------------------------------------------
  # 2. Top-level LibBin::Enum, LibBin::Bitfield, scalar constants & removed aliases
  # ---------------------------------------------------------------------------
  def test_top_level_constants_and_removed_v2_aliases
    assert_equal(false, LibBin::Structure.const_defined?(:Enum, false))
    assert_equal(false, LibBin::Structure.const_defined?(:Bitfield, false))

    %i[
      Int8 UInt8 Int16 UInt16 Int16_LE UInt16_LE Int16_BE UInt16_BE
      Int32 UInt32 Int32_LE UInt32_LE Int32_BE UInt32_BE
      Int64 UInt64 Int64_LE UInt64_LE Int64_BE UInt64_BE
      Half PGHalf Flt Flt_LE Flt_BE
      Double Double_LE Double_BE Borland48 Float80 Float128 Str ZStr Skip AlignTo
      UTF16 UTF16Raw UTF16_LE UTF16_LERaw UTF16_BE UTF16_BERaw
      Enum Bitfield
    ].each do |cname|
      assert(LibBin.const_defined?(cname, false), "Expected LibBin::#{cname} to be defined")
    end

    e = Class.new(LibBin::Enum) do
      type :uint16
      map ALPHA: 10, BETA: 20
    end
    assert_equal(LibBin::UInt16, e.type)
    assert_equal({ ALPHA: 10, BETA: 20 }, e.map)
    assert_equal(:BETA, e.load([20].pack("v"), endian: :little))

    bf = Class.new(LibBin::Bitfield) do
      type :int32_be
      bit_order :lsb
      map code: 8, neg: [8, :int], rest: 16
    end
    assert_equal(LibBin::Int32_BE, bf.type)
    assert_equal(:lsb, bf.bit_order)
    decoded = bf.load([0x0000ff07].pack("N"), endian: :little)
    assert_equal(7, decoded.code)
    assert_equal(-1, decoded.neg)
    assert_equal(0, decoded.rest)

    # DSL return values, 0-arg getters (including nil when unset), hash form, always_align, and setter forms
    unset_e = Class.new(LibBin::Enum)
    assert_nil(unset_e.map)
    assert_same(unset_e, unset_e.type(:uint8))
    assert_same(unset_e, unset_e.map({ X: 1, Y: 2 }))
    assert_equal(LibBin::UInt8, unset_e.type)
    assert_equal({ X: 1, Y: 2 }, unset_e.map)

    unset_bf = Class.new(LibBin::Bitfield)
    assert_nil(unset_bf.map)
    assert_same(unset_bf, unset_bf.type(:uint16))
    assert_same(unset_bf, unset_bf.bit_order(:msb))
    assert_same(unset_bf, unset_bf.map({ a: 4, b: 12 }))
    assert_equal(LibBin::UInt16, unset_bf.type)
    assert_equal(:msb, unset_bf.bit_order)
    assert_equal([4, 12], [unset_bf.map[:a][0], unset_bf.map[:b][0]])

    ext_e = Class.new(LibBin::Enum)
    ext_e.type = :uint16
    ext_e.map = { P: 5 }
    assert_equal(LibBin::UInt16, ext_e.type)
    assert_equal(:P, ext_e.load([5].pack("v"), endian: :little))

    ext_bf = Class.new(LibBin::Bitfield)
    ext_bf.type = :uint16
    ext_bf.bit_order = :msb
    ext_bf.map = { hi: 8, lo: 8 }
    assert_equal(LibBin::UInt16, ext_bf.type)
    assert_equal(:msb, ext_bf.bit_order)
    assert_equal(0x12, ext_bf.load([0x1234].pack("v"), endian: :little).hi)

    aa = Class.new(LibBin::Structure) do
      uint32 :v, align: true
      always_align true
    end
    assert_equal(4, aa.always_align)
    assert_same(aa, aa.always_align(16))
    assert_equal(16, aa.always_align)
    aa.always_align = 8
    assert_equal(8, aa.always_align)

    %i[set_type set_type_size set_map set_bit_order].each do |removed|
      assert_equal(false, e.respond_to?(removed))
      assert_equal(false, bf.respond_to?(removed))
    end
  end

  # ---------------------------------------------------------------------------
  # 3. Strict 1-bit Boolean Bitfields + Numeric Opt-Out
  # ---------------------------------------------------------------------------
  def test_strict_boolean_bitfields_and_numeric_opt_outs
    bf_klass = Class.new(LibBin::Bitfield) do
      type :uint16
      map(
        flag_a: 1,
        flag_b: :bool,
        flag_c: { bits: 1 },
        num_u: [1, :uint],
        num_s: [1, :int],
        num_hash: { bits: 1, bool: false },
        num_hs: { bits: 1, signed: true },
        payload: 9
      )
    end

    fresh = bf_klass.new
    assert_equal(false, fresh.flag_a)
    assert_equal(false, fresh.flag_a?)
    assert_equal(false, fresh.flag_b)
    assert_equal(false, fresh.flag_b?)
    assert_equal(false, fresh.flag_c)
    assert_equal(false, fresh.flag_c?)
    assert_nil(fresh.num_u)
    assert_nil(fresh.num_s)
    assert_nil(fresh.num_hash)
    assert_nil(fresh.num_hs)

    zero_bf = bf_klass.load("\x00\x00".b, endian: :little)
    assert_equal(false, zero_bf.flag_a)
    assert_equal(0, zero_bf.num_u)
    assert_equal(0, zero_bf.num_s)
    assert_equal(0, zero_bf.num_hash)
    assert_equal(0, zero_bf.num_hs)

    # Strict TypeError on non-boolean assignment for 1-bit booleans
    [0, 1, nil, "true", :true].each do |bad|
      assert_raises(TypeError, "Expected TypeError assigning #{bad.inspect}") { fresh.flag_a = bad }
      assert_raises(TypeError, "Expected TypeError assigning #{bad.inspect}") { fresh.flag_b = bad }
      assert_raises(TypeError, "Expected TypeError assigning #{bad.inspect}") { fresh.flag_c = bad }
    end

    fresh.flag_a = true
    fresh.flag_c = true
    fresh.num_u = 1
    fresh.num_s = -1
    fresh.num_hash = 1
    fresh.num_hs = -1
    fresh.payload = 0x155

    assert_equal(true, fresh.flag_a?)
    assert_equal(false, fresh.flag_b?)
    assert_equal(true, fresh.flag_c?)

    dumped = "".b
    bf_klass.dump(fresh, dumped, endian: :little)
    reloaded = bf_klass.load(dumped, endian: :little)
    assert_equal(true, reloaded.flag_a)
    assert_equal(false, reloaded.flag_b)
    assert_equal(true, reloaded.flag_c)
    assert_equal(1, reloaded.num_u)
    assert_equal(-1, reloaded.num_s)
    assert_equal(1, reloaded.num_hash)
    assert_equal(-1, reloaded.num_hs)
    assert_equal(0x155, reloaded.payload)

    # Bypass setter using ivar and ensure dump still enforces TypeError
    broken = bf_klass.new
    broken.instance_variable_set(:@flag_b, 1)
    assert_raises(TypeError) { bf_klass.dump(broken, "".b, endian: :little) }
    broken.instance_variable_set(:@flag_b, nil)
    assert_raises(TypeError) { bf_klass.dump(broken, "".b, endian: :little) }

    # Inline Structure.bitfield + leaf fast path
    s_klass = Class.new(LibBin::Structure) do
      uint32 :id
      bitfield :flags, :uint16, { a: 1, b: :bool, c: [1, :uint], d: 13 }
    end

    raw = [10, 0b101_0000000000_1_0_1].pack("Vv") + [20, 0b010_0000000000_0_1_0].pack("Vv")
    recs = s_klass.load(raw, endian: :little, length: :eof)
    assert_equal(2, recs.length)
    assert_equal(10, recs[0].id)
    assert_equal(true, recs[0].flags.a)
    assert_equal(false, recs[0].flags.b)
    assert_equal(1, recs[0].flags.c)
    assert_equal(true, recs[0].flags.a?)
    assert_equal(false, recs[0].flags.b?)
    assert_equal(20, recs[1].id)
    assert_equal(false, recs[1].flags.a)
    assert_equal(true, recs[1].flags.b)
    assert_equal(0, recs[1].flags.c)

    out_le = "".b
    s_klass.dump(recs, out_le, endian: :little, length: recs.length)
    assert_equal(raw, out_le)

    out_be = "".b
    s_klass.convert(raw, out_be, input_endian: :little, output_endian: :big, length: :eof)
    be_recs = s_klass.load(out_be, endian: :big, length: :eof)
    assert_equal([true, false, 1], [be_recs[0].flags.a, be_recs[0].flags.b, be_recs[0].flags.c])
  end

  # ---------------------------------------------------------------------------
  # 4. Uniform Keyword Signatures Across All Types & Instance Methods
  # ---------------------------------------------------------------------------
  def test_uniform_keyword_signatures_and_instance_methods
    s_klass = Class.new(LibBin::Structure) do
      uint32 :val
      zstring :name, 6
    end
    e_klass = Class.new(LibBin::Enum) do
      type :uint16
      map ONE: 1, TWO: 2
    end
    bf_klass = Class.new(LibBin::Bitfield) do
      type :uint16
      map on: 1, code: 15
    end
    u_klass = Class.new(LibBin::Union) do
      uint32 :i
      float :f
    end

    # Legacy positional endian/previous_offset calls must reject extra positional arguments
    assert_raises(ArgumentError) { s_klass.load("\x01\x00\x00\x00hi\x00\x00\x00\x00".b, false) }
    assert_raises(ArgumentError) { LibBin::UInt32.load("\x01\x00\x00\x00".b, false) }
    assert_raises(ArgumentError) { LibBin::Str.load("abcd".b, false, 4) }
    assert_raises(ArgumentError) { LibBin::Half.load("\x00\x3c".b, false) }
    assert_raises(ArgumentError) { LibBin::UTF16.load("a\x00\x00\x00".b, false) }
    assert_raises(ArgumentError) { e_klass.load("\x01\x00".b, false) }
    assert_raises(ArgumentError) { bf_klass.load("\x01\x00".b, false) }
    assert_raises(ArgumentError) { u_klass.load("\x01\x00\x00\x00".b, false) }

    # Structure instance methods __load / __dump / __convert / __size / __shape
    raw_le = [0x11223344].pack("V") + "hi\x00\x00\x00\x00".b
    inst = s_klass.new.__load(raw_le, endian: :little)
    assert_equal(0x11223344, inst.val)
    assert_equal("hi", inst.name)
    assert_equal(10, inst.__size)
    assert_equal(10, s_klass.size(inst, previous_offset: 0))
    sh = inst.__shape(previous_offset: 4)
    assert_equal(4, sh.val.first)
    assert_equal(7, sh.val.last)
    assert_equal(6, sh.name.size)
    assert_equal(13, sh.name.last)

    out_dump = "".b
    inst.__dump(out_dump, endian: :little)
    assert_equal(raw_le, out_dump)

    out_conv = "".b
    conv_inst = s_klass.new.__convert(raw_le, out_conv, input_endian: :little, output_endian: :big)
    assert_equal(0x11223344, conv_inst.val)
    assert_equal([0x11223344].pack("N") + "hi\x00\x00\x00\x00".b, out_conv)

    # Numeric, Float, Str, ZStr, UTF16, Enum, Bitfield, Union keyword APIs
    assert_equal(1.0, LibBin::Half.load("\x00\x3c".b, endian: :little))
    assert_equal(2, LibBin::Half.size(nil, previous_offset: 0))
    assert_equal(0..1, LibBin::Half.shape(nil, previous_offset: 0).range)

    assert_equal(:ONE, e_klass.load([1].pack("n"), endian: :big))
    assert_equal(4, e_klass.size(nil, previous_offset: 0, length: 2))
    assert_equal(10..13, e_klass.shape(nil, previous_offset: 10, length: 2).range)

    bf_inst = bf_klass.load([0b101_1].pack("v"), endian: :little)
    assert_equal(true, bf_inst.on)
    assert_equal(5, bf_inst.code)
    assert_equal(2, bf_klass.size(bf_inst, previous_offset: 0))
    assert_equal(8..9, bf_klass.shape(bf_inst, previous_offset: 8).range)

    u_inst = u_klass.load([1.0].pack("e"), endian: :little)
    assert_in_delta(1.0, u_inst.f, 1e-6)
    assert_equal(4, u_klass.size(u_inst))
    assert_equal(16..19, u_inst.__shape(previous_offset: 16).range)

    u16_bytes = "OK".encode(Encoding::UTF_16LE).b + "\x00\x00".b
    assert_equal("OK", LibBin::UTF16.load(u16_bytes, endian: :little))
    assert_equal(6, LibBin::UTF16.size("OK"))
    assert_equal(4..9, LibBin::UTF16.shape("OK", previous_offset: 4).range)
    u16_conv = "".b
    assert_equal("OK", LibBin::UTF16.convert(u16_bytes, u16_conv, input_endian: :little, output_endian: :big))
    assert_equal("OK".encode(Encoding::UTF_16BE).b + "\x00\x00".b, u16_conv)
  end

  # ---------------------------------------------------------------------------
  # 5. Uniform offset: & limit: Across Input Types & Data Types
  # ---------------------------------------------------------------------------
  def test_uniform_offset_and_limit_across_inputs_and_types
    s_klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint16 :b
    end
    e_klass = Class.new(LibBin::Enum) do
      type :uint16
      map A: 10, B: 20, C: 30
    end
    bf_klass = Class.new(LibBin::Bitfield) do
      type :uint16
      map on: 1, hi: 15
    end
    u_klass = Class.new(LibBin::Union) do
      uint16 :u
      int16 :s
    end

    # Prefix 4 bytes of junk, payload of 6 bytes (3 uint16s), trailing 4 bytes of junk
    raw = "\xff\xee\xdd\xcc".b + [10, 20, 30].pack("v3") + "\x99\x88\x77\x66".b

    inputs = [raw, StringIO.new(raw), IO::Buffer.for(raw)]
    Tempfile.create(["libbin_offlim", ".bin"], binmode: true) do |tf|
      tf.write(raw)
      tf.flush
      tf.rewind

      (inputs + [tf]).each do |src|
        src.rewind if src.respond_to?(:rewind)
        assert_equal(20, LibBin::UInt16.load(src, endian: :little, offset: 6, limit: 2))

        src.rewind if src.respond_to?(:rewind)
        arr = LibBin::UInt16.load(src, endian: :little, offset: 4, limit: 4, length: :eof)
        assert_equal([10, 20], arr)

        src.rewind if src.respond_to?(:rewind)
        recs = s_klass.load(src, endian: :little, offset: 4, limit: 4, length: :eof)
        assert_equal(1, recs.length)
        assert_equal(10, recs[0].a)
        assert_equal(20, recs[0].b)

        src.rewind if src.respond_to?(:rewind)
        assert_equal([:B, :C], e_klass.load(src, endian: :little, offset: 6, limit: 4, length: :eof))

        src.rewind if src.respond_to?(:rewind)
        bfs = bf_klass.load(src, endian: :little, offset: 6, limit: 4, length: :eof)
        assert_equal(2, bfs.length)
        assert_equal([false, 10], [bfs[0].on, bfs[0].hi])

        src.rewind if src.respond_to?(:rewind)
        us = u_klass.load(src, endian: :little, offset: 6, limit: 4, length: :eof)
        assert_equal([20, 30], us.map(&:u))

        src.rewind if src.respond_to?(:rewind)
        assert_equal("AB", LibBin::Str.load("\x00\x00ABCD\x00\x00".b, offset: 2, limit: 2, length: :eof)) if src.equal?(raw)
      end
    end

    # Str, ZStr, UTF16 on String/StringIO/File with offset & limit
    zraw = "\xff\xfeHello\x00World".b
    assert_equal("Hello", LibBin::ZStr.load(zraw, offset: 2, limit: 6))
    assert_equal("abc", LibBin::ZStr.load("\x00\x00abcde".b, offset: 2, limit: 3))
    assert_equal("Hel", LibBin::Str.load(zraw, offset: 2, limit: 3, length: :eof))
    assert_raises(LibBin::EOFError) { LibBin::UInt32.load(raw, endian: :little, offset: 4, limit: 2) }
    assert_raises(LibBin::EOFError) { s_klass.load(raw, endian: :little, offset: 4, limit: 2) }
    assert_raises(LibBin::EOFError) { LibBin::Str.load("\x00\x00abcde".b, offset: 2, limit: 3, length: 5) }

    u16raw = "\xff\xff".b + "Hi!".encode(Encoding::UTF_16LE).b + "\x00\x00ZZ".b
    [u16raw, StringIO.new(u16raw)].each do |src|
      assert_equal("Hi!", LibBin::UTF16_LE.load(src, offset: 2, limit: 8))
      src.rewind if src.respond_to?(:rewind)
      assert_equal("Hi", LibBin::UTF16_LE.load(src, offset: 2, limit: 4, length: :eof))
    end
  end

  # ---------------------------------------------------------------------------
  # 6. length: :eof, count: N, count: :eof, Compositional 2D Arrays, & Override Invalidation
  # ---------------------------------------------------------------------------
  def test_eof_bulk_compositional_arrays_and_leaf_invalidation
    row_klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint16 :b
    end

    # Partial trailing bytes on :eof must raise EOFError across scalar / Enum / Bitfield / Structure
    assert_raises(LibBin::EOFError) { LibBin::UInt32.load("\x01\x02\x03\x04\x05".b, endian: :little, length: :eof) }
    assert_raises(LibBin::EOFError) { row_klass.load("\x01\x02\x03\x04\x05\x06".b, endian: :little, length: :eof) }

    enum_t = Class.new(LibBin::Enum) do
      type :uint16
      map A: 1, B: 2, C: 3
    end
    bf_t = Class.new(LibBin::Bitfield) do
      type :uint16
      map on: 1, val: 15
    end

    assert_raises(LibBin::EOFError) { enum_t.load("\x01\x00\x02".b, endian: :little, length: :eof) }
    assert_raises(LibBin::EOFError) { bf_t.load("\x01\x00\x02".b, endian: :little, length: :eof) }

    # Struct with count: N, count: :eof, and compositional count: + length: (2D matrix + strings)
    matrix_klass = Class.new(LibBin::Structure) do
      uint16 :rows, count: 2, length: 3
      string :tags, 4, count: 2
      uint32 :tail, count: :eof
    end

    raw = [1, 2, 3, 4, 5, 6].pack("v6") + "tag1tag2" + [100, 200, 300].pack("V3")
    m = matrix_klass.load(raw, endian: :little)
    assert_equal([[1, 2, 3], [4, 5, 6]], m.rows)
    assert_equal(["tag1", "tag2"], m.tags)
    assert_equal([100, 200, 300], m.tail)
    dumped = "".b
    matrix_klass.dump(m, dumped, endian: :little)
    assert_equal(raw, dumped)
    conv = "".b
    matrix_klass.convert(raw, conv, input_endian: :little, output_endian: :big)
    expected_be = [1, 2, 3, 4, 5, 6].pack("n6") + "tag1tag2" + [100, 200, 300].pack("N3")
    assert_equal(expected_be, conv)

    # Partial trailing bytes in count: :eof field
    bad_eof_struct = Class.new(LibBin::Structure) { uint32 :vals, count: :eof }
    err = assert_raises(LibBin::EOFError) do
      bad_eof_struct.load([1, 2].pack("V2") + "\xaa\xbb".b, endian: :little)
    end
    assert_equal(8, err.offset)
    assert_equal(2, err.index)

    # Leaf struct containing uint32 + Enum + Bitfield + override invalidation
    leaf_klass = Class.new(LibBin::Structure) do
      uint32 :id
      field :kind, enum_t
      field :flags, bf_t
    end

    leaf_raw = ([10, 1, 0b101_1].pack("Vvv") + [20, 2, 0b110_0].pack("Vvv")).b
    loaded1 = leaf_klass.load(leaf_raw, endian: :little, length: :eof)
    assert_equal([10, :A, true, 5], [loaded1[0].id, loaded1[0].kind, loaded1[0].flags.on, loaded1[0].flags.val])
    assert_equal([20, :B, false, 6], [loaded1[1].id, loaded1[1].kind, loaded1[1].flags.on, loaded1[1].flags.val])

    # Define a custom override on the Enum subclass after fast path ran; cache must invalidate cleanly
    enum_t.define_singleton_method(:load) do |input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil|
      val = super(input, endian: endian, length: length, offset: offset, limit: limit, parent: parent, index: index)
      val == :A ? :OVERRIDDEN_A : val
    end
    loaded2 = leaf_klass.load(leaf_raw, endian: :little, length: :eof)
    assert_equal([:OVERRIDDEN_A, :B], loaded2.map(&:kind))
  end

  # ---------------------------------------------------------------------------
  # 7. Zero-Overhead State, Deep Nesting (> 16), Exception Cleanup, & GC.compact
  # ---------------------------------------------------------------------------
  def test_transient_state_lifecycle_deep_nesting_and_gc_compaction
    # Build > 16 nested Struct levels to force heap state spillover past inline_states[16]
    leaf = Class.new(LibBin::Structure) do
      uint16 :val
    end
    chain = [leaf]
    18.times do
      child = chain.last
      wrapper = Class.new(LibBin::Structure) do
        field :inner, child
      end
      chain << wrapper
    end
    root = chain.last

    raw = [0x4242].pack("v")
    obj = root.load(raw, endian: :little)

    idle_empty_size = ObjectSpace.memsize_of(leaf.new)
    heap_state_inst = leaf.new
    heap_state_inst.__position = 0
    state_overhead = ObjectSpace.memsize_of(heap_state_inst) - idle_empty_size
    assert_operator(state_overhead, :>=, 64)

    idle_wrapper_inst = chain[1].new
    idle_wrapper_inst.inner = leaf.new
    idle_wrapper_size = ObjectSpace.memsize_of(idle_wrapper_inst)
    idle_leaf_inst = leaf.new
    idle_leaf_inst.val = 0x4242
    idle_leaf_size = ObjectSpace.memsize_of(idle_leaf_inst)

    # Walk all 19 levels verifying values & zero residual C state memsize
    cur = obj
    18.times do
      assert_equal(idle_wrapper_size, ObjectSpace.memsize_of(cur))
      cur = cur.inner
    end
    assert_equal(idle_leaf_size, ObjectSpace.memsize_of(cur))
    assert_equal(0x4242, cur.val)

    dumped = "".b
    root.dump(obj, dumped, endian: :little)
    assert_equal(raw, dumped)
    conv = "".b
    root.convert(raw, conv, input_endian: :little, output_endian: :big)
    assert_equal([0x4242].pack("n"), conv)

    cur = obj
    18.times do
      assert_equal(idle_wrapper_size, ObjectSpace.memsize_of(cur))
      cur = cur.inner
    end
    assert_equal(idle_leaf_size, ObjectSpace.memsize_of(cur))

    # Exception mid-load cleans up transient state back to idle memsize (zero C state)
    boom_klass = Class.new(LibBin::Structure) do
      uint16 :first
      uint32 :failing
    end
    idle_boom = boom_klass.new
    idle_boom.first = 1
    idle_boom_size = ObjectSpace.memsize_of(idle_boom)
    partial = boom_klass.new
    silence_output do
      assert_raises(LibBin::EOFError) { partial.__load("\x01\x02\x03".b, endian: :little) }
    end
    assert_equal(idle_boom_size, ObjectSpace.memsize_of(partial))

    # GC.compact invoked mid-load inside a proc/offset callback
    compact_klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint16 :b, offset: proc {
        GC.compact if GC.respond_to?(:compact)
        2
      }
      uint32 :c
    end
    cdata = [11, 22, 33].pack("vvV")
    cobj = compact_klass.load(cdata, endian: :little)
    assert_equal([11, 22, 33], [cobj.a, cobj.b, cobj.c])
    manual_3 = compact_klass.new
    manual_3.a = 1; manual_3.b = 2; manual_3.c = 3
    assert_equal(ObjectSpace.memsize_of(manual_3), ObjectSpace.memsize_of(cobj))
  end

  def test_raising_error_output_detaches_inline_stack_state
    klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint32 :b, condition: 'a == 1'
    end

    failing_output = Object.new
    def failing_output.print(*)
      raise "output write failed"
    end

    idle = klass.new
    idle.a = 1
    idle_size = ObjectSpace.memsize_of(idle)

    partial = klass.new
    LibBin.with_output(failing_output) do
      err = assert_raises(RuntimeError) do
        partial.__load([1, 2].pack("vv"), endian: :little)
      end
      assert_equal("output write failed", err.message)
      assert_equal(idle_size, ObjectSpace.memsize_of(partial))

      10.times do
        err2 = assert_raises(RuntimeError) do
          klass.load([1, 2].pack("vv"), endian: :little)
        end
        assert_equal("output write failed", err2.message)
      end
    end

    GC.start
    GC.compact if GC.respond_to?(:compact)
    assert_equal(1, partial.a)
    assert_equal(idle_size, ObjectSpace.memsize_of(partial))
  end
end
