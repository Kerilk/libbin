require_relative 'helper'
require 'zlib'

class LibBinDslErgonomicsTest < Minitest::Test

  # ---------------------------------------------------------------------------
  # 1. Configurable null_offset sentinel
  # ---------------------------------------------------------------------------
  def test_null_offset_nil_allows_zero_absolute_and_relative_offsets
    abs_klass = Class.new(LibBin::Structure) do
      uint32 :ptr, offset: 8
      uint32 :first_val, offset: 'ptr', null_offset: nil
    end
    raw0 = [0x11223344, 0x22334455, 0].pack("V3")
    obj = abs_klass.load(raw0.b, endian: :little)
    assert_equal(0, obj.ptr)
    assert_equal(0x11223344, obj.first_val)
    assert_equal(0..3, obj.__shape.first_val.range)
    assert_equal(12, obj.__size)

    out = StringIO.new.binmode
    abs_klass.convert(StringIO.new(raw0), out, input_endian: :little, output_endian: :big)
    assert_equal([0x11223344, 0, 0].pack("N3"), out.string)

    rel_klass = Class.new(LibBin::Structure) do
      uint32 :rel_off
      uint32 :payload, offset: 'rel_off', relative_offset: true, null_offset: nil
    end
    outer = Class.new(LibBin::Structure) do
      uint32 :tag
      field :child, rel_klass
    end
    outer_raw2 = [0xaa, 0].pack("V2")
    o2 = outer.load(outer_raw2.b, endian: :little)
    assert_equal(0, o2.child.rel_off)
    assert_equal(0, o2.child.payload)
    assert_equal(4..7, o2.__shape.child.payload.range)
  end

  def test_null_offset_custom_sentinel_and_default_and_proc_nil
    klass = Class.new(LibBin::Structure) do
      int32 :off_neg
      uint32 :off_max
      uint32 :off_zero
      uint32 :val_neg, offset: 'off_neg', null_offset: -1
      uint32 :val_max, offset: 'off_max', null_offset: 0xffffffff
      uint32 :val_default_zero, offset: 'off_zero'
      uint32 :val_proc_nil, offset: proc { nil }
    end

    assert_equal(-1, klass.fields[3].null_offset)
    assert_equal(0xffffffff, klass.fields[4].null_offset)
    assert_equal(0, klass.fields[5].null_offset)

    # Absent sentinels (-1, 0xffffffff, 0) + nil proc -> all skipped
    raw_absent = [-1, 0xffffffff, 0, 0x99887766].pack("l<V3")
    obj = klass.load(raw_absent.b, endian: :little)
    assert_nil(obj.val_neg)
    assert_nil(obj.val_max)
    assert_nil(obj.val_default_zero)
    assert_nil(obj.val_proc_nil)
    sh = obj.__shape
    assert_nil(sh.val_neg)
    assert_nil(sh.val_max)
    assert_nil(sh.val_default_zero)
    assert_nil(sh.val_proc_nil)

    # Present at offset 12 even with custom sentinels when offsets == 12
    raw_present = [12, 12, 12, 0x12345678].pack("l<V3")
    obj2 = klass.load(raw_present.b, endian: :little)
    assert_equal(0x12345678, obj2.val_neg)
    assert_equal(0x12345678, obj2.val_max)
    assert_equal(0x12345678, obj2.val_default_zero)

    out = "".b
    klass.dump(obj, out, endian: :little)
    assert_equal([-1, 0xffffffff, 0].pack("l<V2"), out)
  end

  # ---------------------------------------------------------------------------
  # 2. Non-seekable / streaming IO
  # ---------------------------------------------------------------------------
  def test_streaming_pipe_load_dump_and_convert
    pkt_klass = Class.new(LibBin::Structure) do
      uint8 :tag
      uint32 :id, align: true
      zstring :name
      align_to 4
      utf16_le :label, 4
      uint16 :tail, align: 4
    end

    src = pkt_klass.new
    src.tag = 7
    src.id = 0x11223344
    src.name = "Ab"
    src.label = "Hi!"
    src.tail = 0x5566

    # Verify pipe roundtrip (load + dump + convert with align + skip + strings + utf16)
    r_dump, w_dump = IO.pipe
    r_dump.binmode
    w_dump.binmode
    writer = Thread.new do
      pkt_klass.dump(src, w_dump, endian: :little)
      w_dump.close
    end
    loaded = pkt_klass.load(r_dump, endian: :little)
    r_dump.close
    writer.join

    assert_equal(7, loaded.tag)
    assert_equal(0x11223344, loaded.id)
    assert_equal("Ab", loaded.name)
    assert_equal("Hi!", loaded.label)
    assert_equal(0x5566, loaded.tail)

    # Verify byte layout matches StringIO dump identically
    expected = "".b
    pkt_klass.dump(src, expected, endian: :little)

    r_in, w_in = IO.pipe
    r_out, w_out = IO.pipe
    [r_in, w_in, r_out, w_out].each(&:binmode)
    t_in = Thread.new { w_in.write(expected); w_in.close }
    t_conv = Thread.new do
      pkt_klass.convert(r_in, w_out, input_endian: :little, output_endian: :big)
      r_in.close
      w_out.close
    end
    converted_bytes = r_out.read
    r_out.close
    t_in.join
    t_conv.join

    expected_be = "".b
    pkt_klass.convert(expected, expected_be, input_endian: :little, output_endian: :big)
    assert_equal(expected_be, converted_bytes)
  end

  def test_streaming_gzip_and_minimal_duck_stream
    klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint32 :b, align: true
      zstring :s
      align_to 4
      utf16_be :u
    end
    stride_klass = Class.new(klass) do
      stride 24
    end

    obj = stride_klass.new
    obj.a = 0x1234
    obj.b = 0x56789abc
    obj.s = "hi"
    obj.u = "ok"

    gz_buf = StringIO.new("".b)
    Zlib::GzipWriter.wrap(gz_buf) do |gz|
      stride_klass.dump(obj, gz, endian: :little)
    end
    gz_in = StringIO.new(gz_buf.string)
    loaded_gz = nil
    Zlib::GzipReader.wrap(gz_in) do |gz|
      loaded_gz = stride_klass.load(gz, endian: :little)
    end
    assert_equal(0x1234, loaded_gz.a)
    assert_equal(0x56789abc, loaded_gz.b)
    assert_equal("hi", loaded_gz.s)
    assert_equal("ok", loaded_gz.u)

    # Minimal duck-typed reader/writer (no tell, no seek, no readline)
    min_writer = Class.new do
      attr_reader :buf
      def initialize; @buf = "".b; end
      def write(s); @buf << s; s.bytesize; end
    end.new
    stride_klass.dump(obj, min_writer, endian: :little)
    assert_equal(24, min_writer.buf.bytesize)

    min_reader = Class.new do
      def initialize(b); @b = b; @p = 0; end
      def read(n)
        return nil if @p >= @b.bytesize
        s = @b.byteslice(@p, n)
        @p += s.bytesize
        s
      end
    end.new(min_writer.buf)
    loaded_min = stride_klass.load(min_reader, endian: :little)
    assert_equal("hi", loaded_min.s)
    assert_equal("ok", loaded_min.u)
    assert_equal(0x56789abc, loaded_min.b)

    # Backward seek on a non-seekable stream must raise IOError
    bad_seek = Class.new(LibBin::Structure) do
      uint32 :x
      uint32 :y, offset: 2
    end
    r, w = IO.pipe
    w.write([1, 2, 3].pack("V3"))
    w.close
    silence_output { assert_raises(IOError) { bad_seek.load(r, endian: :little) } }
    r.close
  end

  # ---------------------------------------------------------------------------
  # 3. Layout directives: skip, align_to / pad_to, stride
  # ---------------------------------------------------------------------------
  def test_skip_and_align_to_directives
    klass = Class.new(LibBin::Structure) do
      uint8 :hdr
      skip 3, fill: 0xaa
      uint16 :val
      align_to 8, fill: 0xff
      uint8 :last_byte
      pad_to 16, fill: 0xee
    end

    obj = klass.new
    obj.hdr = 1
    obj.val = 0x2233
    obj.last_byte = 9

    out = "".b
    klass.dump(obj, out, endian: :little)
    expected = [1, 0xaa, 0xaa, 0xaa, 0x2233, 0xff, 0xff, 9].pack("C4S<C3") + ("\xee".b * 7)
    assert_equal(16, out.bytesize)
    assert_equal(expected, out)

    # Verify load + convert preserve original padding bytes during convert!
    raw_in = [1, 0x11, 0x22, 0x33, 0x2233, 0x44, 0x55, 9, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd].pack("C4S<C10")
    conv_out = "".b
    conv_obj = klass.convert(raw_in, conv_out, input_endian: :little, output_endian: :big)
    assert_equal(1, conv_obj.hdr)
    assert_equal(0x2233, conv_obj.val)
    assert_equal(9, conv_obj.last_byte)
    expected_conv = raw_in.dup
    expected_conv[4, 2] = [0x2233].pack("S>")
    assert_equal(expected_conv, conv_out)

    # Zero-byte align_to at already-aligned position emits no padding shape and writes 0 bytes
    already_aligned = Class.new(LibBin::Structure) do
      uint32 :a
      align_to 4
    end
    aa_out = "".b
    aa = already_aligned.load([42].pack("V"), endian: :little)
    already_aligned.dump(aa, aa_out, endian: :little)
    assert_equal(4, aa_out.bytesize)
    assert_equal([0..3], aa.__shape.leaves(include_padding: true).map(&:range))
    assert_equal([], aa.__shape.gaps)

    # Dynamic skip with count and condition
    dyn_klass = Class.new(LibBin::Structure) do
      uint8 :n
      skip 2, count: 'n'
      uint8 :ok, condition: 'n > 0'
      skip 2, condition: 'n == 0'
    end
    d = dyn_klass.load([2, 0xff, 0xee, 0xdd, 0xcc, 77].pack("C6"), endian: :little)
    assert_equal(77, d.ok)
    assert_equal(6, d.__size)
    d0 = dyn_klass.load([0, 0xaa, 0xbb].pack("C3"), endian: :little)
    assert_nil(d0.ok)
    assert_equal(3, d0.__size)
  end

  def test_structure_stride_and_inheritance_and_overflow_error
    base = Class.new(LibBin::Structure) do
      uint32 :a
      uint16 :b
      stride 16
    end
    child = Class.new(base) do
      uint16 :c
    end
    assert_equal(16, child.stride)

    arr_klass = Class.new(LibBin::Structure) do
      field :items, base, count: 2
    end

    raw = [1, 2].pack("Vv") + "\x99".b * 10 + [3, 4].pack("Vv") + "\x77".b * 10
    arr = arr_klass.load(raw, endian: :little)
    assert_equal([1, 3], arr.items.map(&:a))
    assert_equal([2, 4], arr.items.map(&:b))
    assert_equal(16, arr.items[0].__size)
    assert_equal(32, arr.__size)
    assert_equal([6..15, 22..31], arr.__shape.gaps)

    dump_out = "".b
    arr_klass.dump(arr, dump_out, endian: :little)
    assert_equal(32, dump_out.bytesize)
    assert_equal([1, 2].pack("Vv") + "\x00".b * 10 + [3, 4].pack("Vv") + "\x00".b * 10, dump_out)

    conv_out = "".b
    arr_klass.convert(raw, conv_out, input_endian: :little, output_endian: :big)
    expected_conv = [1, 2].pack("Nn") + "\x99".b * 10 + [3, 4].pack("Nn") + "\x77".b * 10
    assert_equal(expected_conv, conv_out)

    # Dynamic stride + empty strided struct
    empty_strided = Class.new(LibBin::Structure) do
      stride 12
    end
    es = empty_strided.load("\x00".b * 12, endian: :little)
    sh = es.__shape
    assert_equal(12, sh.size)
    assert_equal([0..11], sh.gaps)

    # Exceeding stride without out-of-line offset raises
    bad_stride = Class.new(LibBin::Structure) do
      uint32 :a
      uint32 :b
      stride 4
    end
    assert_raises(RuntimeError) { silence_output { bad_stride.load("\x00".b * 8, endian: :little) } }

    # Stride validation
    assert_raises(ArgumentError) { Class.new(LibBin::Structure) { stride 0 } }
    assert_raises(TypeError) { Class.new(LibBin::Structure) { stride :bad } }
  end

  # ---------------------------------------------------------------------------
  # 4. ZStr / zstring / trim: true and UTF-16
  # ---------------------------------------------------------------------------
  def test_zstring_and_trim_fixed_and_nul_terminated
    klass = Class.new(LibBin::Structure) do
      zstring :fixed_pad, 8
      zstring :fixed_full, 4
      string :trimmed_opt, 6, trim: true
      string :raw_str, 6
      zstring :dynamic_z
      uint16 :sentinel
    end

    raw = "hi\x00XYZ\x00\x00" + "ABCD" + "ok\x00\x00\x00\x00" + "raw\x00ab" + "hello\x00" + [0x1234].pack("v")
    [raw, StringIO.new(raw), IO::Buffer.for(raw)].each do |input|
      obj = klass.load(input, endian: :little)
      assert_equal("hi", obj.fixed_pad)
      assert_equal("ABCD", obj.fixed_full)
      assert_equal("ok", obj.trimmed_opt)
      assert_equal("raw\x00ab", obj.raw_str)
      assert_equal("hello", obj.dynamic_z)
      assert_equal(0x1234, obj.sentinel)
    end

    obj = klass.load(raw, endian: :little)
    assert_equal(32, obj.__size)

    conv_out = "".b
    klass.convert(raw, conv_out, input_endian: :little, output_endian: :big)
    expected_conv = raw[0...-2] + [0x1234].pack("n")
    assert_equal(expected_conv, conv_out)

    dumped = "".b
    klass.dump(obj, dumped, endian: :little)
    expected_dump = "hi\x00\x00\x00\x00\x00\x00" + "ABCD" + "ok\x00\x00\x00\x00" + "raw\x00ab" + "hello\x00" + [0x1234].pack("v")
    assert_equal(expected_dump, dumped)
  end

  def test_utf16_strings_endianness_surrogates_and_trimming
    klass = Class.new(LibBin::Structure) do
      utf16 :stream_fixed, 6
      utf16_le :le_nul
      utf16_be :be_fixed, 4, trim: false
      uint8 :marker
    end

    emoji = "A\u{1F600}!" # 1 + 2 (surrogate pair) + 1 = 4 code units
    sample = " Café"     # 5 code units
    raw_le = (sample.encode(Encoding::UTF_16LE).b + "\x00\x00") +
             (emoji.encode(Encoding::UTF_16LE).b + "\x00\x00") +
             ("w\x00x\x00".encode(Encoding::UTF_16BE).b) +
             [0x7f].pack("C")

    obj = klass.load(raw_le, endian: :little)
    assert_equal(sample, obj.stream_fixed)
    assert_equal(emoji, obj.le_nul)
    assert_equal("w\x00x\x00", obj.be_fixed)
    assert_equal(0x7f, obj.marker)
    assert_equal(raw_le.bytesize, obj.__size)

    # Cross-endian convert: stream_fixed swaps LE->BE; le_nul stays LE; be_fixed stays BE
    conv_be = "".b
    klass.convert(raw_le, conv_be, input_endian: :little, output_endian: :big)
    expected_be = (sample.encode(Encoding::UTF_16BE).b + "\x00\x00") +
                  (emoji.encode(Encoding::UTF_16LE).b + "\x00\x00") +
                  ("w\x00x\x00".encode(Encoding::UTF_16BE).b) +
                  [0x7f].pack("C")
    assert_equal(expected_be, conv_be)

    # Embedded garbage after NUL in trimmed fixed utf16 must not raise
    trim_klass = Class.new(LibBin::Structure) do
      utf16_le :s, 4
    end
    bad_tail = "Hi".encode(Encoding::UTF_16LE).b + "\x00\x00\x00\xd8".b
    assert_equal("Hi", trim_klass.load(bad_tail, endian: :little).s)
  end

  # ---------------------------------------------------------------------------
  # 5. Bitfield upgrades
  # ---------------------------------------------------------------------------
  def test_bitfield_msb_per_field_signed_and_bool
    dec3n = Class.new(LibBin::Structure) do
      bitfield :nrm, :uint32, {
        pad: 2,
        z: { bits: 10, signed: true },
        y: { bits: 10, signed: true },
        x: { bits: 10, signed: true }
      }, bit_order: :msb

      bitfield :flags, :uint16, {
        active: :bool,
        mode: { bits: 3, signed: false },
        bias: { bits: 4, signed: true },
        locked: { type: :bool }
      }, bit_order: :lsb
    end

    # x = -1 (0x3ff), y = 511 (0x1ff), z = -512 (0x200), pad = 1 -> 01_1000000000_0111111111_1111111111
    word_nrm = (1 << 30) | (0x200 << 20) | (0x1ff << 10) | 0x3ff
    # active=true(1), mode=5(101), bias=-3(1101 -> 0xd), locked=false(0), rem=0xa000
    word_flags = (1 << 0) | (5 << 1) | (0xd << 4) | (0 << 8) | 0xa000
    raw = [word_nrm, word_flags].pack("Vv")

    obj = dec3n.load(raw, endian: :little)
    assert_equal(1, obj.nrm.pad)
    assert_equal(-512, obj.nrm.z)
    assert_equal(511, obj.nrm.y)
    assert_equal(-1, obj.nrm.x)
    assert_equal(true, obj.flags.active)
    assert_equal(true, obj.flags.active?)
    assert_equal(5, obj.flags.mode)
    assert_equal(-3, obj.flags.bias)
    assert_equal(false, obj.flags.locked)
    assert_equal(false, obj.flags.locked?)
    assert_equal(0xa000, obj.flags.__remainder)

    out = "".b
    dec3n.dump(obj, out, endian: :little)
    assert_equal(raw, out)

    # __remainder masking in :msb mode keeps low unused bits
    msb_part = Class.new(LibBin::Bitfield) do
      self.type = :uint16
      self.bit_order = :msb
      self.map = { hi: 4, ok: :bool }
    end
    bf = msb_part.new
    bf.__remainder = 0xffff
    assert_equal(0x07ff, bf.__remainder)

    # Overflow check in :msb mode
    assert_raises(ArgumentError) do
      Class.new(LibBin::Bitfield) do
        self.type = :uint8
        self.bit_order = :msb
        self.map = { a: 5, b: 4 }
      end
    end
  end

  # ---------------------------------------------------------------------------
  # 6. Union and choice
  # ---------------------------------------------------------------------------
  def test_union_named_anonymous_nested_mutation_and_convert
    # MOT2File::Record pattern with anonymous inline union
    record_klass = Class.new(LibBin::Structure) do
      int16 :bone_index
      int8 :animation_track
      int8 :format
      int16 :num_keys
      union align: 4 do
        uint32 :offset
        float :value
      end
    end

    assert_equal(12, record_klass.new.__size)
    raw = [-1, 2, 0, 1, 0, 0x3f800000].pack("s<ccS<S<V")
    rec = record_klass.load(raw, endian: :little)
    assert_in_delta(1.0, rec.value, 1e-6)
    assert_equal(0x3f800000, rec.offset)
    assert_equal([], rec.__shape.overlaps)

    rec.value = 2.0
    assert_equal(0x40000000, rec.offset)
    dumped = "".b
    record_klass.dump(rec, dumped, endian: :little)
    assert_equal([0x40000000].pack("V"), dumped[8, 4])

    conv = "".b
    record_klass.convert(raw, conv, input_endian: :little, output_endian: :big)
    assert_equal([0x3f800000].pack("N"), conv[8, 4])

    # Named union with nested Structure and array in-place mutation
    inner = Class.new(LibBin::Structure) do
      uint16 :x
      uint16 :y
    end
    outer = Class.new(LibBin::Structure) do
      union :u do
        field :pair, inner
        uint32 :word
        uint8 :bytes, length: 4
      end
    end

    o = outer.load([0x0102, 0x0304].pack("v2"), endian: :little)
    assert_equal(0x0102, o.u.pair.x)
    assert_equal(0x03040102, o.u.word)
    assert_equal([2, 1, 4, 3], o.u.bytes)

    # Read-only inspection leaves active member & bytes untouched, while in-place mutation flushes!
    o.u.pair.x = 0x5566
    assert_equal(0x03045566, o.u.word)
    out_be = "".b
    outer.dump(o, out_be, endian: :big)
    # Since pair was mutated, active was :pair, so BE dump swaps x and y as uint16_be!
    assert_equal([0x5566, 0x0304].pack("n2"), out_be)
  end

  def test_anonymous_and_named_struct_and_nameless_field_embedding
    # 1. Anonymous struct inside Union (C11 PointerBase pattern)
    ptr_union = Class.new(LibBin::Union) do
      struct do
        uint32_le :pmclass
        uint16_le :pmenum
      end
      uint32_le :btype
    end
    assert_equal(6, ptr_union.union_size)

    raw_u = [0x11223344, 0x5566].pack("V v")
    u = ptr_union.load(raw_u, endian: :little)
    assert_equal(0x11223344, u.pmclass)
    assert_equal(0x5566, u.pmenum)
    assert_equal(0x11223344, u.btype)

    u.pmenum = 0x7788
    assert_equal(0x11223344, u.pmclass)
    assert_equal(0x7788, u.pmenum)
    out_u = "".b
    ptr_union.dump(u, out_u, endian: :big)
    assert_equal([0x11223344, 0x5566].pack("Vv"), raw_u)
    assert_equal([0x11223344, 0x7788].pack("Vv"), out_u)

    # 2. Named inline struct + conditional anonymous struct inside Structure
    sub_pair = Class.new(LibBin::Structure) do
      uint16 :lo
      uint16 :hi
    end
    pkt = Class.new(LibBin::Structure) do
      struct :hdr do
        uint8 :version
        uint8 :flags
      end
      struct condition: 'hdr\version >= 2' do
        uint16 :ext_a
        uint16 :ext_b
      end
      struct :entries, count: 'hdr\flags' do
        uint16 :val
      end
    end

    raw_v1 = [1, 2, 100, 200].pack("C2 v2")
    p1 = pkt.load(raw_v1, endian: :little)
    assert_equal(1, p1.hdr.version)
    assert_nil(p1.ext_a)
    assert_nil(p1.ext_b)
    assert_equal([100, 200], p1.entries.map(&:val))
    assert_equal(["hdr.version", "hdr.flags", "entries[0].val", "entries[1].val"], p1.__shape.leaves.map(&:path))

    raw_v2 = [2, 1, 0x1234, 0x5678, 999].pack("C2 v3")
    p2 = pkt.load(raw_v2, endian: :little)
    assert_equal(0x1234, p2.ext_a)
    assert_equal(0x5678, p2.ext_b)
    assert_equal([999], p2.entries.map(&:val))
    # Anonymous struct fields appear cleanly at enclosing scope in shape helpers
    assert_equal(["hdr.version", "hdr.flags", "ext_a", "ext_b", "entries[0].val"], p2.__shape.leaves.map(&:path))
    assert_equal([], p2.__shape.overlaps)
    assert_includes(p2.__shape.to_table, "ext_a")
    refute_includes(p2.__shape.to_table, "__anon_")

    out_v2 = "".b
    pkt.dump(p2, out_v2, endian: :little)
    assert_equal(raw_v2, out_v2)

    # 3. Nameless field / struct / union inclusion of factored classes + transitive embedding
    common_hdr = Class.new(LibBin::Structure) do
      uint16 :magic
      union do
        uint32 :tag_i
        float  :tag_f
      end
    end
    container = Class.new(LibBin::Structure) do
      field common_hdr
      struct sub_pair
      union ptr_union
    end

    c = container.new
    c.magic = 0xabcd
    c.tag_f = 1.0
    c.lo = 11
    c.hi = 22
    c.pmclass = 33
    c.pmenum = 44

    c_out = "".b
    container.dump(c, c_out, endian: :little)
    c2 = container.load(c_out, endian: :little)
    assert_equal(0xabcd, c2.magic)
    assert_equal(0x3f800000, c2.tag_i)
    assert_in_delta(1.0, c2.tag_f, 1e-6)
    assert_equal(11, c2.lo)
    assert_equal(22, c2.hi)
    assert_equal(33, c2.pmclass)
    assert_equal(44, c2.pmenum)

    # 4. Union containing nested Structure inside anonymous struct (recursive sample_instance sizing)
    nested_union = Class.new(LibBin::Union) do
      struct do
        field :pair, sub_pair
        uint16 :tail
      end
      uint32 :raw32
    end
    assert_equal(6, nested_union.union_size)

    # 5. Error checks on invalid anonymous embeds / 1-arg field
    assert_raises(ArgumentError) { Class.new(LibBin::Structure) { field :only_name } }
    assert_raises(ArgumentError) { Class.new(LibBin::Structure) { struct(count: 2) { uint8 :x } } }
    assert_raises(ArgumentError) { Class.new(LibBin::Structure) { union(length: 2) { uint8 :x } } }
    assert_raises(ArgumentError) { Class.new(LibBin::Structure) { field(nil, sub_pair, count: 2) } }
  end

  def test_choice_symbol_string_proc_range_nil_and_sequence
    sub_a = Class.new(LibBin::Structure) { uint16 :v }
    sub_b = Class.new(LibBin::Structure) { uint32 :v }

    pkt = Class.new(LibBin::Structure) do
      uint8 :kind
      choice :body, :kind, {
        0 => nil,
        1 => :uint16,
        2..3 => sub_b,
        4 => sub_a
      }, default: :uint32, align: true
    end

    assert_equal(4, pkt.fields[1].align)

    # kind == 0 -> body is nil (and skips alignment seek!)
    p0 = pkt.load([0].pack("C"), endian: :little)
    assert_nil(p0.body)
    assert_equal(1, p0.__size)

    # kind == 1 -> align 4 -> 3 bytes pad + uint16
    p1 = pkt.load([1, 0, 0, 0, 0x2233].pack("C4v"), endian: :little)
    assert_equal(0x2233, p1.body)
    assert_equal(6, p1.__size)

    # kind == 3 (Range match) -> sub_b
    p3 = pkt.load([3, 0, 0, 0, 0xdeadbeef].pack("C4V"), endian: :little)
    assert_equal(0xdeadbeef, p3.body.v)

    # No default raises when unmatched
    strict = Class.new(LibBin::Structure) do
      uint8 :tag
      choice :val, :tag, { 1 => :uint8 }
    end
    assert_raises(RuntimeError) { silence_output { strict.load([9, 1].pack("C2"), endian: :little) } }

    # Sequence of choices with offset + nil case must not seek on nil entries
    seq_pkt = Class.new(LibBin::Structure) do
      uint8 :n
      uint8 :types, count: 'n'
      uint32 :offsets, count: 'n'
      choice :items, proc { types[__iterator] }, {
        0 => nil,
        1 => :uint16,
        2 => :float
      }, count: 'n', sequence: true, offset: proc { offsets[__iterator] }
    end
    raw_seq = [2, 0, 1, 0xdeadbeef, 11, 0x1234].pack("C3V2v")
    sq = seq_pkt.load(raw_seq, endian: :little)
    assert_equal([nil, 0x1234], sq.items)
  end

  # ---------------------------------------------------------------------------
  # 7. DataShape reverse-engineering helpers
  # ---------------------------------------------------------------------------
  def test_datashape_leaves_gaps_overlaps_and_to_table
    hdr = Class.new(LibBin::Structure) do
      uint32 :magic
      uint16 :version
    end
    pkt = Class.new(LibBin::Structure) do
      field :header, hdr
      align_to 8
      uint32 :a, offset: 12
      uint32 :b, offset: 14 # overlaps a at 14..15!
      uint16 :arr, count: 2, offset: 20
      union :u, offset: 24 do
        uint32 :i
        float :f
      end
      stride 32
    end

    # Bytes: 0..3 magic, 4..5 version, 6..7 pad, 8..11 GAP, 12..15 a, 14..17 b,
    # 18..19 GAP, 20..23 arr[0..1], 24..27 u (NOT overlapping!), 28..31 GAP
    buf = "\x00".b * 32
    buf[0, 6] = [0x4d414749, 1].pack("Vv")
    buf[12, 4] = [0x11111111].pack("V")
    buf[14, 4] = [0x22222222].pack("V")
    buf[20, 4] = [10, 20].pack("v2")
    buf[24, 4] = [0x3f800000].pack("V")

    obj = pkt.load(buf, endian: :little)
    sh = obj.__shape

    leaf_paths = sh.leaves.map(&:path)
    assert_equal(["header.magic", "header.version", "a", "b", "arr[0]", "arr[1]", "u"], leaf_paths)

    leaf_paths_pad = sh.leaves(include_padding: true).map(&:path)
    assert_includes(leaf_paths_pad, "__pad_1")

    assert_equal([8..11, 18..19, 28..31], sh.gaps)
    assert_equal([6..11, 18..19, 28..31], sh.gaps(ignore_padding: true))
    assert_equal([8..11, 18..19, 28..35], sh.gaps(total_size: 36))

    ovs = sh.overlaps
    assert_equal(1, ovs.length)
    assert_equal(14..15, ovs[0].range)
    assert_equal(["a", "b"], ovs[0].entries.map(&:path))

    tbl = sh.to_table
    assert_includes(tbl, "header.magic")
    assert_includes(tbl, "<PAD>")
    assert_includes(tbl, "<GAP>")
    assert_includes(tbl, "[OVERLAP]")
    assert_includes(tbl, "Overlaps: 1")

    tbl_collapsed = sh.to_table(max_depth: 1, collapse_arrays: true, show_gaps: false)
    assert_includes(tbl_collapsed, "header")
    assert_includes(tbl_collapsed, "arr[0..1] (2x)")
    refute_includes(tbl_collapsed, "header.magic")
    refute_includes(tbl_collapsed, "<GAP>")
  end

  # ---------------------------------------------------------------------------
  # 8. GC.stress sanity check on C paths
  # ---------------------------------------------------------------------------
  def test_gc_stress_on_new_c_paths
    klass = Class.new(LibBin::Structure) do
      zstring :name
      skip 2
      align_to 4
      uint32 :off
      uint16 :val, offset: 'off', null_offset: -1
      stride 24
    end

    raw = "abc\x00".b + "\x00\x00".b + "\x00\x00".b + [16].pack("V") + "\x00\x00\x00\x00".b + [99].pack("v") + "\x00".b * 6
    prev = GC.stress
    begin
      GC.stress = true
      2.times do
        obj = klass.load(raw, endian: :little)
        assert_equal("abc", obj.name)
        assert_equal(99, obj.val)
      end
    ensure
      GC.stress = prev
    end
  end
end
