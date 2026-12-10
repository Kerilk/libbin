require_relative 'helper'

class LibBinHygieneTest < Minitest::Test

  # --- GC Compaction Tests ---

  class CompactLeaf < LibBin::Structure
    uint32 :a
    float  :b
  end

  class CompactUnion < LibBin::Union
    uint32 :as_u32
    float  :as_f32
  end

  class CompactContainer < LibBin::Structure
    uint16 :count
    align_to 4
    field  :leaves, CompactLeaf, length: 'count'
    zstring :label, 8
    field  :u, CompactUnion
  end

  def test_gc_compaction_moves_and_updates_references
    # Allocate numerous Field and Structure instances plus expressions to span heap pages
    structs = 200.times.map do |i|
      s = CompactContainer.new
      s.count = 2
      s.leaves = 2.times.map do |j|
        l = CompactLeaf.new
        l.a = i * 10 + j
        l.b = (i + j) * 0.5
        l
      end
      s.label = "lbl#{i}"
      u = CompactUnion.new
      u.as_u32 = 0x3f800000
      s.u = u
      s
    end

    dyn_klass = Class.new(LibBin::Structure) do
      uint32 :x
      uint32 :y, condition: 'x > 0'
    end

    if GC.respond_to?(:verify_compaction_references)
      params = GC.method(:verify_compaction_references).parameters.map(&:last)
      if params.include?(:expand_heap)
        GC.verify_compaction_references(expand_heap: true, toward: :empty)
      elsif params.include?(:double_heap)
        GC.verify_compaction_references(double_heap: true, toward: :empty)
      else
        GC.verify_compaction_references(toward: :empty)
      end
    elsif GC.respond_to?(:compact)
      GC.compact
    end

    # Verify Field metadata, Structure data, dump/load/convert, and DSL expressions after compaction
    assert_equal(:count, CompactContainer.fields[0].name)
    assert_equal(:leaves, CompactContainer.fields[2].name)

    buf = "".b
    CompactContainer.dump(structs[42], buf, endian: :little)
    reloaded = CompactContainer.load(buf, endian: :little)
    assert_equal(2, reloaded.count)
    assert_equal(420, reloaded.leaves[0].a)
    assert_in_delta(21.5, reloaded.leaves[1].b, 1e-6)
    assert_equal("lbl42", reloaded.label)
    assert_in_delta(1.0, reloaded.u.as_f32, 1e-6)

    out_be = "".b
    converted = CompactContainer.convert(buf, out_be, input_endian: :little, output_endian: :big)
    assert_equal(421, converted.leaves[1].a)
    reloaded_be = CompactContainer.load(out_be, endian: :big)
    assert_equal(421, reloaded_be.leaves[1].a)

    dyn = dyn_klass.load([5, 99].pack("VV"), endian: :little)
    assert_equal(5, dyn.x)
    assert_equal(99, dyn.y)
  end

  # --- Structured Exception Tests ---

  class LeafRecord < LibBin::Structure
    uint32 :first
    uint32 :second
  end

  class NestedParent < LibBin::Structure
    uint16 :header
    field  :leaf, LeafRecord
  end

  class ValidatedStruct < LibBin::Structure
    uint16 :tag
    uint32 :magic, expect: 0xdeadbeef
  end

  class CountValidated < LibBin::Structure
    uint32 :vals, count: 3, expect: proc { __value < 100 }
  end

  class CountStruct < LibBin::Structure
    uint8  :items, count: 4
  end

  class StridedStruct < LibBin::Structure
    uint32 :a
    uint32 :b
    stride 4
  end

  class ChoiceStruct < LibBin::Structure
    uint8 :kind
    choice :body, :kind, { 1 => :uint16 }
  end

  def test_exception_hierarchy
    assert_operator(LibBin::Error, :<, RuntimeError)
    assert_operator(LibBin::EOFError, :<, LibBin::Error)
    assert_operator(LibBin::ValidationError, :<, LibBin::Error)
    assert_operator(LibBin::AlignmentError, :<, LibBin::Error)
  end

  def test_eof_error_metadata_scalar_leaf_and_vector_index
    err = nil
    LibBin.with_output(nil) do
      # Only 6 bytes: :first succeeds (4 bytes -> offset 4), :second fails
      err = assert_raises(LibBin::EOFError) do
        LeafRecord.load("\x01\x00\x00\x00\x02\x00".b, endian: :little)
      end
    end
    assert_kind_of(RuntimeError, err)
    assert_equal(LeafRecord, err.structure)
    assert_equal(:second, err.field)
    assert_equal(4, err.offset)
    assert_nil(err.index)

    # Inside length: 3 vector of structs -> element index 2 fails on :second
    two_and_half = [1, 2, 3, 4, 5].pack("V*") + "\x06\x00".b
    err_vec = nil
    LibBin.with_output(nil) do
      err_vec = assert_raises(LibBin::EOFError) do
        LeafRecord.load(two_and_half, endian: :little, length: 3)
      end
    end
    assert_equal(LeafRecord, err_vec.structure)
    assert_equal(:second, err_vec.field)
    assert_equal(20, err_vec.offset)
    assert_equal(2, err_vec.index)
  end

  def test_nested_error_preserves_innermost_context_and_output_logging
    err_io = StringIO.new
    err = nil
    LibBin.with_output(err_io) do
      # 2 bytes header + 4 bytes leaf.first + 2 truncated bytes for leaf.second
      data = [0x1122].pack("v") + [0x33445566].pack("V") + "\x77\x88".b
      err = assert_raises(LibBin::EOFError) do
        NestedParent.load(data, endian: :little)
      end
    end
    assert_equal(LeafRecord, err.structure)
    assert_equal(:second, err.field)
    assert_equal(6, err.offset)
    assert_match(/LeafRecord.*second/, err_io.string)
    assert_match(/NestedParent.*leaf/, err_io.string)

    # output = nil still populates all exception metadata with zero output
    err2 = nil
    LibBin.with_output(nil) do
      err2 = assert_raises(LibBin::EOFError) do
        NestedParent.load("\x11\x22\x33\x44\x55\x66".b, endian: :little)
      end
    end
    assert_equal(LeafRecord, err2.structure)
    assert_equal(:second, err2.field)
    assert_equal(6, err2.offset)
  end

  def test_count_index_and_validation_error_metadata
    err_eof = nil
    LibBin.with_output(nil) do
      # Fails on byte 2 (index 2 of count: 4)
      err_eof = assert_raises(LibBin::EOFError) do
        CountStruct.load("\x01\x02".b, endian: :little)
      end
    end
    assert_equal(CountStruct, err_eof.structure)
    assert_equal(:items, err_eof.field)
    assert_equal(2, err_eof.offset)
    assert_equal(2, err_eof.index)

    err_val = nil
    LibBin.with_output(nil) do
      bad = [0x1234].pack("v") + [0xcafebabe].pack("V")
      err_val = assert_raises(LibBin::ValidationError) do
        ValidatedStruct.load(bad, endian: :little)
      end
    end
    assert_kind_of(LibBin::Error, err_val)
    assert_equal(ValidatedStruct, err_val.structure)
    assert_equal(:magic, err_val.field)
    assert_equal(2, err_val.offset)
    assert_nil(err_val.index)

    # Validation failure on repeated count field captures failing element index & start offset
    err_cnt_val = nil
    LibBin.with_output(nil) do
      data = [10, 20, 200].pack("VVV")
      err_cnt_val = assert_raises(LibBin::ValidationError) do
        CountValidated.load(data, endian: :little)
      end
    end
    assert_equal(CountValidated, err_cnt_val.structure)
    assert_equal(:vals, err_cnt_val.field)
    assert_equal(8, err_cnt_val.offset)
    assert_equal(2, err_cnt_val.index)

    # Validation failure on dump captures output offset
    cv = CountValidated.new
    cv.vals = [10, 250, 30]
    err_dump = nil
    LibBin.with_output(nil) do
      err_dump = assert_raises(LibBin::ValidationError) do
        CountValidated.dump(cv, "".b, endian: :little)
      end
    end
    assert_equal(CountValidated, err_dump.structure)
    assert_equal(:vals, err_dump.field)
    assert_equal(4, err_dump.offset)
    assert_equal(1, err_dump.index)
  end

  def test_alignment_and_structural_errors
    assert_raises(LibBin::AlignmentError) do
      LibBin::Structure::Field.new(:x, LibBin::Structure::UInt32, nil, nil, nil, false, nil, false, 3, nil, 0, nil)
    end
    assert_raises(LibBin::AlignmentError) do
      LibBin::Structure::AlignTo.load("".b, endian: :little, length: 6)
    end
    assert_raises(LibBin::AlignmentError) do
      Class.new(LibBin::Structure) { align_to 5 }
    end
    assert_raises(LibBin::AlignmentError) do
      Class.new(LibBin::Structure) { |k| k.always_align = 6 }
    end
    assert_raises(LibBin::AlignmentError) do
      Class.new(LibBin::Structure) { field :dyn, proc { LibBin::Structure::UInt32 }, align: true }
    end
    assert_raises(LibBin::AlignmentError) do
      Class.new(LibBin::Structure) do
        uint8 :k
        choice :v, :k, { 1 => proc { LibBin::UInt32 } }, align: true
      end
    end

    LibBin.with_output(nil) do
      err_stride = assert_raises(LibBin::Error) do
        StridedStruct.load([1, 2].pack("VV"), endian: :little)
      end
      assert_equal(StridedStruct, err_stride.structure)

      err_choice = assert_raises(LibBin::Error) do
        ChoiceStruct.load("\x09\x00\x00".b, endian: :little)
      end
      assert_equal(ChoiceStruct, err_choice.structure)
      assert_equal(:body, err_choice.field)
    end
  end

  # --- Fiber / Thread / Ractor Safety Tests ---

  def test_fiber_local_endian_and_output_with_helpers
    orig_endian = LibBin.default_endian
    other_endian = (orig_endian == :big) ? :little : :big
    orig_out = LibBin.output

    log_a = StringIO.new
    log_b = StringIO.new

    f1 = Fiber.new do
      LibBin.default_endian = :big
      LibBin.output = log_a
      assert_equal(:big, LibBin.default_endian)
      assert_same(log_a, LibBin.output)

      child = Fiber.new { [LibBin.default_endian, LibBin.output] }
      Fiber.yield(:mid1)
      [LibBin.default_endian, LibBin.output, child.resume]
    end

    f2 = Fiber.new do
      LibBin.default_endian = :little
      LibBin.output = log_b
      assert_equal(:little, LibBin.default_endian)
      assert_same(log_b, LibBin.output)
      Fiber.yield(:mid2)
      [LibBin.default_endian, LibBin.output]
    end

    assert_equal(:mid1, f1.resume)
    assert_equal(:mid2, f2.resume)

    res1 = f1.resume
    res2 = f2.resume
    if Fiber.respond_to?(:[])
      assert_equal([:big, log_a, [:big, log_a]], res1)
    else
      assert_equal([:big, log_a, [orig_endian, orig_out]], res1)
    end
    assert_equal([:little, log_b], res2)

    assert_equal(orig_endian, LibBin.default_endian)
    assert_same(orig_out, LibBin.output)

    # Scoped helpers restore even across exceptions
    custom = StringIO.new
    assert_raises(RuntimeError) do
      LibBin.with_endian(other_endian) do
        LibBin.with_output(custom) do
          assert_equal(other_endian, LibBin.default_endian)
          assert_same(custom, LibBin.output)
          raise "boom"
        end
      end
    end
    assert_equal(orig_endian, LibBin.default_endian)
    assert_same(orig_out, LibBin.output)
  end

  def test_thread_isolation_of_endianness
    threads = 4.times.map do |tid|
      endian = tid.even? ? :big : :little
      Thread.new do
        LibBin.with_endian(endian) do
          50.times do |i|
            bytes = [i + 1, i + 2].pack(endian == :big ? "NN" : "VV")
            obj = LeafRecord.load(bytes)
            assert_equal(i + 1, obj.first)
            assert_equal(i + 2, obj.second)
            dumped = "".b
            LeafRecord.dump(obj, dumped)
            assert_equal(bytes, dumped)
          end
        end
      end
    end
    threads.each(&:join)
  end

  # Never loaded on main Ractor before test_ractor_safety runs
  class RactorFreshStruct < LibBin::Structure
    uint32 :a
    uint16 :b
    uint16 :c
  end

  class RactorDslStruct < LibBin::Structure
    uint8  :flag
    uint16 :count
    uint8  :arr, length: 'count', condition: 'flag == 1'
    zstring :tag, 8
    enum :kind, :uint8, { alpha: 1, beta: 2 }
    bitfield :bits, :uint8, { on: :bool, level: 7 }
  end

  def test_version_constant
    assert_kind_of(String, LibBin::VERSION)
    assert(LibBin::VERSION.frozen?)
    assert_match(/\A\d+\.\d+\.\d+\z/, LibBin::VERSION)
  end

  def test_ractor_parallel_load_dump_convert_and_errors
    return unless defined?(Ractor)

    with_silenced_experimental_warning do
      ractors = 4.times.map do |rid|
        Ractor.new(rid) do |id|
          big = id.even?
          LibBin.default_endian = big ? :big : :little

          # 1. Structure never loaded on main Ractor (exercises Ractor-local flags cache)
          pack_fmt = big ? "Nnn" : "Vvv"
          raw = [100 + id, 200 + id, 300 + id].pack(pack_fmt)
          fresh = LibBinHygieneTest::RactorFreshStruct.load(raw)
          out = "".b
          LibBinHygieneTest::RactorFreshStruct.dump(fresh, out)
          conv_out = "".b
          LibBinHygieneTest::RactorFreshStruct.convert(raw, conv_out)

          # 2. DSL expressions, Enum, and Bitfield (shareable procs & maps)
          dsl_raw = [1, 3].pack(big ? "Cn" : "Cv") + "\x0a\x0b\x0c".b +
                    "hi\x00\x00\x00\x00\x00\x00".b + "\x02\x0b".b
          dsl = LibBinHygieneTest::RactorDslStruct.load(dsl_raw)

          # 3. Structured exception inside non-main Ractor with silenced output
          eof_info = LibBin.with_output(nil) do
            begin
              LibBinHygieneTest::RactorFreshStruct.load([1, 2].pack("Nn"), endian: :big)
              nil
            rescue LibBin::EOFError => e
              [e.structure.name, e.field, e.offset]
            end
          end

          [fresh.a, fresh.b, fresh.c, out == raw, conv_out, dsl.arr, dsl.tag,
           dsl.kind, dsl.bits.on?, dsl.bits.level, eof_info]
        end
      end

      results = ractors.map { |r| r.respond_to?(:value) ? r.value : r.take }
      results.each_with_index do |(a, b, c, roundtrip_ok, conv_out, arr, tag, kind, bits_on, bits_level, eof_info), rid|
        assert_equal(100 + rid, a)
        assert_equal(200 + rid, b)
        assert_equal(300 + rid, c)
        assert(roundtrip_ok)
        opposite_fmt = rid.even? ? "Vvv" : "Nnn"
        assert_equal([100 + rid, 200 + rid, 300 + rid].pack(opposite_fmt), conv_out)
        assert_equal([10, 11, 12], arr)
        assert_equal("hi", tag)
        assert_equal(:beta, kind)
        assert_equal(true, bits_on)
        assert_equal(5, bits_level)
        assert_equal(["LibBinHygieneTest::RactorFreshStruct", :c, 6], eof_info)
      end
    end
  end
end
