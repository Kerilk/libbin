require_relative 'helper'

class LibBinFastPathsTest < Minitest::Test

  def sample_schema
    inner = Class.new(LibBin::Structure) do
      float :x
      half  :u
      uint8 :tags, length: 4
    end
    outer = Class.new(LibBin::Structure) do
      string :magic, 4
      uint16 :num_items
      field  :items, inner, length: 'num_items'
      uint32 :aligned_val, align: 8
      string :label
    end
    [outer, inner]
  end

  def build_sample(outer, inner)
    o = outer.new
    o.magic = "TEST"
    o.num_items = 3
    o.items = 3.times.map do |i|
      it = inner.new
      it.x = (i + 1) * 1.5
      it.u = (i + 1) * 0.25
      it.tags = [i, i + 10, i + 20, i + 30]
      it
    end
    o.aligned_val = 0x12345678
    o.label = "hello\x00"
    o
  end

  def test_string_load_dump_convert
    outer, inner = sample_schema
    orig = build_sample(outer, inner)

    [:little, :big].each do |endian|
      sio = StringIO.new("".b, "wb")
      outer.dump(orig, sio, endian: endian)
      expected = sio.string

      str_out = "".b
      outer.dump(orig, str_out, endian: endian)
      assert_equal(expected, str_out)

      loaded = outer.load(str_out, endian: endian)
      assert_equal("TEST", loaded.magic)
      assert_equal(3, loaded.num_items)
      assert_equal([1.5, 3.0, 4.5], loaded.items.map(&:x))
      assert_equal([0.25, 0.5, 0.75], loaded.items.map(&:u))
      assert_equal([[0, 10, 20, 30], [1, 11, 21, 31], [2, 12, 22, 32]], loaded.items.map(&:tags))
      assert_equal(0x12345678, loaded.aligned_val)
      assert_equal("hello\x00", loaded.label)

      other_endian = (endian == :little) ? :big : :little
      conv_out = "".b
      outer.convert(str_out, conv_out, input_endian: endian, output_endian: other_endian)
      reloaded = outer.load(conv_out, endian: other_endian)
      assert_equal(0x12345678, reloaded.aligned_val)
      assert_equal([1.5, 3.0, 4.5], reloaded.items.map(&:x))
      assert_equal("hello\x00", reloaded.label)
    end

    # Frozen string raises FrozenError on dump
    assert_raises(FrozenError) { outer.dump(orig, "".b.freeze, endian: :little) }

    # EOF on String raises RuntimeError / EOFError
    silence_output do
      assert_raises(RuntimeError) { outer.load("TE".b, endian: :little) }
      nul_struct = Class.new(LibBin::Structure) { string :s }
      assert_raises(EOFError) { nul_struct.load("".b, endian: :little) }
    end

    # Standalone scalar on String
    s = "".b
    LibBin::Structure::UInt32_BE.dump(0xdeadbeef, s)
    assert_equal("\xde\xad\xbe\xef".b, s)
    assert_equal(0xdeadbeef, LibBin::Structure::UInt32_BE.load(s))
  end

  def test_io_buffer_load_dump_convert
    skip "IO::Buffer not available" unless defined?(IO::Buffer)

    outer, inner = sample_schema
    orig = build_sample(outer, inner)

    with_silenced_experimental_warning do
      [:little, :big].each do |endian|
        other_endian = (endian == :little) ? :big : :little
        sio = StringIO.new("".b, "wb")
        outer.dump(orig, sio, endian: endian)
        expected = sio.string

        # Dump into growing IO::Buffer
        out_buf = IO::Buffer.new(0)
        outer.dump(orig, out_buf, endian: endian)
        assert_equal(expected, out_buf.get_string)

        # Load from IO::Buffer
        in_buf = IO::Buffer.for(expected)
        loaded = outer.load(in_buf, endian: endian)
        assert_equal("TEST", loaded.magic)
        assert_equal([1.5, 3.0, 4.5], loaded.items.map(&:x))
        assert_equal(0x12345678, loaded.aligned_val)
        assert_equal("hello\x00", loaded.label)

        # Convert between IO::Buffers
        conv_buf = IO::Buffer.new(expected.bytesize)
        outer.convert(in_buf, conv_buf, input_endian: endian, output_endian: other_endian)
        reloaded = outer.load(conv_buf, endian: other_endian)
        assert_equal(0x12345678, reloaded.aligned_val)
        assert_equal([0.25, 0.5, 0.75], reloaded.items.map(&:u))
      end

      # EOF on IO::Buffer
      silence_output do
        assert_raises(RuntimeError) { outer.load(IO::Buffer.for("TE".b), endian: :little) }
      end
    end
  end

  def test_stringio_cursor_sync_modes_and_subclass
    klass = Class.new(LibBin::Structure) do
      uint16 :a
      uint32 :b, offset: 8
      uint16 :c
    end

    # Non-zero initial pos, seek-past-end zero-fill, final pos sync
    obj = klass.new
    obj.a = 0x1122
    obj.b = 0x33445566
    obj.c = 0x7788
    out = StringIO.new("\xaa\xbb".b, "r+b")
    out.pos = 2
    klass.dump(obj, out, endian: :little)
    assert_equal(14, out.pos)
    assert_equal("\xaa\xbb\x22\x11\x00\x00\x00\x00\x66\x55\x44\x33\x88\x77".b, out.string)

    inp = StringIO.new(out.string, "rb")
    inp.pos = 2
    loaded = klass.load(inp, endian: :little)
    assert_equal(14, inp.pos)
    assert_equal(0x1122, loaded.a)
    assert_equal(0x33445566, loaded.b)
    assert_equal(0x7788, loaded.c)

    # Read-only / write-only / closed StringIO raise standard IOError
    silence_output do
      assert_raises(IOError) { klass.dump(obj, StringIO.new("".b, "rb"), endian: :little) }
      assert_raises(IOError) { klass.load(StringIO.new("".b, "wb"), endian: :little) }
      closed = StringIO.new("".b, "rb")
      closed.close
      assert_raises(IOError) { klass.load(closed, endian: :little) }
    end

    # StringIO subclass overriding read still uses Ruby dispatch
    reads = 0
    sub_sio_class = Class.new(StringIO) do
      define_method(:read) do |*args|
        reads += 1
        super(*args)
      end
    end
    sub_sio = sub_sio_class.new(out.string, "rb")
    sub_sio.pos = 2
    loaded2 = klass.load(sub_sio, endian: :little)
    assert_operator(reads, :>=, 3)
    assert_equal(0x33445566, loaded2.b)

    # Proc expression reading __input.pos sees synced cursor
    pos_seen = nil
    proc_klass = Class.new(LibBin::Structure) do
      uint32 :first
      uint32 :second, condition: proc { pos_seen = __input.pos; true }
    end
    ps = proc_klass.load(StringIO.new([1, 2].pack("V2"), "rb"), endian: :little)
    assert_equal(4, pos_seen)
    assert_equal(2, ps.second)
  end

  def test_large_vector_dump_and_convert
    klass = Class.new(LibBin::Structure) do
      uint32 :vals, length: 100 # 400 bytes > 256-byte stack buffer threshold
    end
    obj = klass.new
    obj.vals = (1..100).to_a

    sio = StringIO.new("".b, "wb")
    klass.dump(obj, sio, endian: :little)
    assert_equal(400, sio.pos)
    assert_equal((1..100).to_a.pack("V*"), sio.string)

    conv = StringIO.new("".b, "wb")
    res = klass.convert(StringIO.new(sio.string, "rb"), conv, input_endian: :little, output_endian: :big)
    assert_equal((1..100).to_a, res.vals)
    assert_equal((1..100).to_a.pack("N*"), conv.string)
  end

  def test_override_detection_and_cache_invalidation
    # 1. Custom field setter/getter override + dynamic monkey-patch after caching
    klass = Class.new(LibBin::Structure) do
      uint32 :val
    end
    s1 = klass.load(StringIO.new([10].pack("V"), "rb"), endian: :little)
    assert_equal(10, s1.val)

    # Now override setter dynamically AFTER klass flags were cached
    klass.remove_method(:val=)
    klass.define_method(:val=) { |v| @val = v * 2 }
    s2 = klass.load(StringIO.new([10].pack("V"), "rb"), endian: :little)
    assert_equal(20, s2.val)

    # Override getter dynamically AFTER klass flags were cached
    klass.remove_method(:val)
    klass.define_method(:val) { @val + 1 }
    out = StringIO.new("".b, "wb")
    klass.dump(s2, out, endian: :little)
    assert_equal([21].pack("V"), out.string)

    # 2. Subclass whose parent defines custom inherited WITHOUT super (like Bayonetta::UByteList)
    base = Class.new(LibBin::Structure) do
      uint32 :raw
      def self.inherited(sub)
        sub.instance_variable_set(:@fields, @fields.dup)
      end
      def __load(input, endian: nil, parent: nil, index: nil)
        flipped = LibBin.resolve_endian(endian) == :big ? :little : :big
        __set_load_state(input, endian: flipped, parent: parent, index: index)
        __load_fields
        __unset_load_state
        self
      end
    end
    sub = Class.new(base)
    wrapper = Class.new(LibBin::Structure) do
      field :item, sub
    end
    w = wrapper.load(StringIO.new([0x12345678].pack("N"), "rb"), endian: :little)
    assert_equal(0x12345678, w.item.raw)

    # 3. Recursive custom __dump calling __dump_fields then child __dump (like BoneIndexTranslateTable)
    tree = Class.new(LibBin::Structure) do
      uint16 :val
      attr_accessor :children
      def __dump(output, endian: nil, parent: nil, index: nil)
        __set_dump_state(output, endian: endian, parent: parent, index: index)
        __dump_fields
        (@children || []).each { |c| c.__dump(output, endian: __output_endian, parent: self) }
        __unset_dump_state
        self
      end
    end
    root_klass = Class.new(LibBin::Structure) do
      field :root, tree
    end
    t1 = tree.new; t1.val = 1
    t2 = tree.new; t2.val = 2
    t3 = tree.new; t3.val = 3
    t1.children = [t2, t3]
    rk = root_klass.new; rk.root = t1
    tout = StringIO.new("".b, "wb")
    root_klass.dump(rk, tout, endian: :little)
    assert_equal([1, 2, 3].pack("v3"), tout.string)
    assert_equal(6, tout.pos)

    # 4. Per-instance singleton override on dump
    simple = Class.new(LibBin::Structure) { uint16 :x }
    inst = simple.new
    inst.x = 5
    inst.define_singleton_method(:x) { 99 }
    sout = StringIO.new("".b, "wb")
    simple.dump(inst, sout, endian: :little)
    assert_equal([99].pack("v"), sout.string)
  end

  def test_nested_fast_path_exception_reporting_and_cleanup
    child = Class.new(LibBin::Structure) do
      uint32 :ok
      uint32 :boom
    end
    parent = Class.new(LibBin::Structure) do
      field :child, child
    end
    grand = Class.new(LibBin::Structure) do
      field :parent, parent
    end

    err_io = StringIO.new
    old_out = LibBin.output
    begin
      LibBin.output = err_io
      inp = StringIO.new([42].pack("V"), "rb")
      g = grand.new
      assert_raises(RuntimeError) { g.__load(inp, endian: :little) }
      lines = err_io.string.lines
      assert_equal(3, lines.size)
      assert_match(/boom/, lines[0])
      assert_match(/child/, lines[1])
      assert_match(/parent/, lines[2])
      assert_equal(4, inp.pos)
      assert_nil(g.__input)
      assert_nil(g.__position)
    ensure
      LibBin.output = old_out
    end
  end
end
