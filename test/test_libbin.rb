require_relative 'helper'
require_relative './example'

def bin_path(filename)
  File.join(__dir__, "binary", filename)
end

def open_bin(filename, &block)
  File::open(bin_path(filename), "rb", &block)
end

def new_stringio()
  StringIO::new.binmode
end

class LibBinTest < Minitest::Test
  SUFFIX = { big: "be", little: "le" }
  OTHER_ENDIAN = { big: :little, little: :big }

  def test_half
    c = Class::new(LibBin::Structure) do
      half   :a, count: 4
      pghalf :b, length: 4
    end

    [:big, :little].each { |endian|
      open_bin("half_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal( (1..4).to_a, s.a )
        assert_equal( (1..4).to_a, s.b )
        shape = s.__shape
        assert_equal( 0x08, shape.b.size)
        assert_equal( 0x08, shape.b.first)
        assert_equal( 0x0f, shape.b.last)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("half_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_half_le
    c = Class::new(LibBin::Structure) do
      half_le   :a, length: 4
      pghalf_le :b, count: 4
    end

    open_bin("half_le.bin") do |f|
      s = c::load(f, endian: :big)
      assert_equal( (1..4).to_a, s.a )
      assert_equal( (1..4).to_a, s.b )
      str = new_stringio
      shape = s.__shape
      assert_equal( 0x08, shape.b.size)
      assert_equal( 0x08, shape.b.first)
      assert_equal( 0x0f, shape.b.last)
      c::dump(s, str, endian: :big)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
      f.rewind
      str = new_stringio
      c::convert(f, str, input_endian: :big, output_endian: :big)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
     end
  end

  def test_half_be
    c = Class::new(LibBin::Structure) do
      half_be   :a, count: 4
      pghalf_be :b, count: 4
    end

    open_bin("half_be.bin") do |f|
      s = c::load(f, endian: :little)
      assert_equal( (1..4).to_a, s.a )
      assert_equal( (1..4).to_a, s.b )
      str = new_stringio
      c::dump(s, str, endian: :little)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
      f.rewind
      str = new_stringio
      c::convert(f, str, input_endian: :little, output_endian: :little)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
    end
  end

  def test_field
    c = Class::new(LibBin::Structure) do
      field :a, LibBin::Structure::Int8
      field :b, LibBin::Structure::Int8
      field :c, LibBin::Structure::Int16
      field :d, LibBin::Structure::Int32
      field :e, LibBin::Structure::Flt
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(1, s.a)
        assert_equal(0, s.b)
        assert_equal(2, s.c)
        assert_equal(3, s.d)
        assert_equal(4.0, s.e)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("simple_layout_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_forced_byte_order
    c = Class::new(LibBin::Structure) do
      int8 :a
      int8 :b
      int16_le :c
      int32_le :d
      float_le :e
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_le.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(1, s.a)
        assert_equal(0, s.b)
        assert_equal(2, s.c)
        assert_equal(3, s.d)
        assert_equal(4.0, s.e)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
      end
    }

    c = Class::new(LibBin::Structure) do
      int8 :a
      int8 :b
      int16_be :c
      int32_be :d
      float_be :e
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_be.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(1, s.a)
        assert_equal(0, s.b)
        assert_equal(2, s.c)
        assert_equal(3, s.d)
        assert_equal(4.0, s.e)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
      end
    }
  end

  def test_simple_layout
    c = Class::new(LibBin::Structure) do
      int8 :a
      int8 :b
      int16 :c
      int32 :d
      float :e
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(1, s.a)
        assert_equal(0, s.b)
        assert_equal(2, s.c)
        assert_equal(3, s.d)
        assert_equal(4.0, s.e)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("simple_layout_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_expect
    c = Class::new(LibBin::Structure) do
      int8 :a, expect: 1
      int8 :b, expect: lambda { |v| v == 0 }
      int16 :c, expect: proc { __value == 2 }
      int32 :d
      float :e
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(1, s.a)
        assert_equal(0, s.b)
        assert_equal(2, s.c)
        assert_equal(3, s.d)
        assert_equal(4.0, s.e)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("simple_layout_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_array
    c = Class::new(LibBin::Structure) do
      int8 :num
      int8 :a, count: 'num'
    end

    open_bin("simple_array.bin") do |f|
      s = c::load(f)
      assert_equal(15,  s.num)
      assert_equal(s.num, s.a.length)
      s.a.each_with_index { |e, i|
         assert_equal(i, e)
      }
      str = new_stringio
      c::dump(s, str)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
    end
  end

  def test_offset
    c = Class::new(LibBin::Structure) do
      int8 :b, offset: 1
      int32 :d, offset: 4
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(0, s.b)
        assert_equal(3, s.d)
      end
    }
  end

  def test_offset_relative
    c = Class::new(LibBin::Structure) do
      int8 :b, offset: 1, relative_offset: true
      int32 :d, offset: 4, relative_offset: true
    end

    [:big, :little].each { |endian|
      open_bin("simple_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal(0, s.b)
        assert_equal(3, s.d)
      end
    }
  end

  def test_sequence
    c = Class::new(LibBin::Structure) do
      int16 :offsets, count: 6
      int16 :data, count: 6, sequence: true, offset: 'offsets[__iterator]'
    end

    [:big, :little].each { |endian|
      open_bin("sequence_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal((1..6).to_a, s.data)
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("sequence_layout_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_sequence_condition
    c = Class::new(LibBin::Structure) do
      int16 :offsets, count: 6
      int16 :data, count: 6, sequence: true,
            offset: 'offsets[__iterator]',
            condition: '__iterator % 2 == 0'
    end

    [:big, :little].each { |endian|
      open_bin("sequence_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal([1, nil, 3, nil, 5, nil], s.data)
      end
    }
  end

  def test_sequence_null
    c = Class::new(LibBin::Structure) do
      int16 :offsets, count: 6
      int16 :data, count: 6, sequence: true, offset: 'offsets[__iterator]'
    end

    [:big, :little].each { |endian|
      open_bin("sequence_null_layout_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal([1, 2, nil, 4, 5, 6], s.data)
      end
    }
  end

  def test_datatypes
    b = Class::new(LibBin::Structure) do
      int8 :a
      int8 :b
    end

    c = Class::new(LibBin::Structure) do
      field :bs, b, count: 5
    end

    open_bin("simple_array.bin") do |f|
      s = c::load(f)
      assert_equal(15,  s.bs[0].a)
      assert_equal(0,  s.bs[0].b)
      (1..4).each { |i|
        assert_equal(2*i - 1, s.bs[i].a)
        assert_equal(2*i    , s.bs[i].b)
      }
    end
  end

  def test_local_reference
    h = Class::new(LibBin::Structure) do
      int32 :offset
      int32 :count
    end
    b = Class::new(LibBin::Structure) do
      field :header, h
      int32 :data, length: 'header.count', offset: 'header.offset'
    end

    [:big, :little].each { |endian|
      open_bin("offset_#{SUFFIX[endian]}.bin") do |f|
        s = b::load(f, endian: endian)
        assert_equal(32, s.header.offset)
        assert_equal(4, s.header.count)
        (0..3).each { |i|
          assert_equal(i+1, s.data[i])
        }
        str = new_stringio
        b::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("offset_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = b::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_remote_reference
    h = Class::new(LibBin::Structure) do
      int32 :offset
      int32 :count
    end
    d = Class::new(LibBin::Structure) do
      int32 :data, count: '..\header.count', offset: '..\header.offset'
    end
    b = Class::new(LibBin::Structure) do
      field :header, h
      field :body, d
    end
    [:big, :little].each { |endian|
      open_bin("offset_#{SUFFIX[endian]}.bin") do |f|
        s = b::load(f, endian: endian)
        assert_equal(32, s.header.offset)
        assert_equal(4, s.header.count)
        (0..3).each { |i|
          assert_equal(i+1, s.body.data[i])
        }
        str = new_stringio
        b::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("offset_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = b::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_class_count
    h = Class::new(LibBin::Structure) do
      half :f
    end
    pgh = Class::new(LibBin::Structure) do
      pghalf :f
    end
    c = Class::new(LibBin::Structure) do
      field :a, h, count: 4
      field :b, pgh, length: lambda { 4 }
    end

    [:big, :little].each { |endian|
      open_bin("half_#{SUFFIX[endian]}.bin") do |f|
        s = c::load(f, endian: endian)
        assert_equal( (1..4).to_a, s.a.collect(&:f) )
        assert_equal( (1..4).to_a, s.b.collect(&:f) )
        str = new_stringio
        c::dump(s, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("half_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          s = c::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_size
    h = Class::new(LibBin::Structure) do
      int32 :offset1
      int16 :offset2
    end
    b = Class::new(LibBin::Structure) do
      int32 :datum1, offset: '..\header\offset1'
      int16 :datum2, offset: proc { __parent.header.offset2 }
    end
    s = Class::new(LibBin::Structure) do
      field :header, h
      field :body, b
    end
    [:little, :big].each { |endian|
      open_bin("test_size_#{SUFFIX[endian]}.bin") do |f|
        str = s::load(f, endian: endian)
        assert_equal(1, str.body.datum1)
        assert_equal(2, str.body.datum2)
        assert_equal(0x22, str.__size)
        shape = str.__shape
        assert_equal(0x22, shape.size)
        assert_equal(0x00, shape.first)
        assert_equal(0x21, shape.last)
        assert_equal(0x06, shape.header.size)
        assert_equal(0x00, shape.header.first)
        assert_equal(0x05, shape.header.last)
        assert_equal(0x04, shape.header.offset1.size)
        assert_equal(0x00, shape.header.offset1.first)
        assert_equal(0x03, shape.header.offset1.last)
        assert_equal(0x12, shape.body.size)
        assert_equal(0x10, shape.body.first)
        assert_equal(0x21, shape.body.last)
      end
    }

    c = Class::new(LibBin::Structure) do
      int8 :num
      int8 :a, count: 'num'
    end

    open_bin("simple_array.bin") do |f|
      s = c::load(f)
      assert_equal(0x10, s.__size)
      shape = s.__shape
      assert_equal(0x10, shape.size)
      assert_equal(0x0f, shape.a.size)
    end

  end

  def test_strings
    b = Class::new(LibBin::Structure) do
      string :h, 5
      string :w, offset: 0x10
    end

    open_bin("test_string.bin") do |f|
      s = b::load(f)
      assert_equal("Hello", s.h)
      assert_equal("World!\x00", s.w)
      shape = s.__shape
      assert_equal(0x17, shape.size)
      assert_equal(0x05, shape.h.size)
      assert_equal(0x07, shape.w.size)
      assert_equal(0x10, shape.w.first)
    end
  end

  def test_strings2
    b = Class::new(LibBin::Structure) do
      string :h, 32
      float :f
    end

    open_bin("test_string2.bin") do |f|
      s = b::load(f)
      assert_equal("Hello"+"\x00"*27, s.h)
      assert_equal(14.5, s.f)
      str = new_stringio
      b::dump(s, str)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
      s.h = "Hello"
      str = new_stringio
      b::dump(s, str)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
    end
  end

  def test_exception
    h = Class::new(LibBin::Structure) do
      int32 :offset1
      int16 :offset2
    end
    b = Class::new(LibBin::Structure) do
      int32 :datum1, offset: '..\header.offset1'
      int16 :datum2, offset: '..\header.offset2'
      int32 :error, length: 4
    end
    s = Class::new(LibBin::Structure) do
      field :header, h
      field :body, b
    end
    silence_output do
      [:little, :big].each { |endian|
        open_bin("test_size_#{SUFFIX[endian]}.bin") do |f|
          assert_raises {
            s::load(f, endian: endian)
          }
          str = new_stringio
          f.rewind
          assert_raises {
            s::convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          }
        end
      }
    end
  end

  def test_exception2
    h = Class::new(LibBin::Structure) do
      int32 :offset1
      int16 :offset2
    end
    b = Class::new(LibBin::Structure) do
      int32 :datum1, offset: '..\header.offset1'
      int16 :datum2, offset: '..\header.offset2'
    end
    s = Class::new(LibBin::Structure) do
      field :header, h
      field :body, b
    end
    silence_output do
      [:little, :big].each { |endian|
        open_bin("test_size_#{SUFFIX[endian]}.bin") do |f|
          struct = s::load(f, endian: endian)
          struct.body.datum2 = nil
          str = new_stringio
          assert_raises {
            s::dump(struct, str)
          }
        end
      }
    end
  end

  def bone_index_translate_helper(bitt)
    [:little, :big].each { |endian|
      open_bin("bone_index_translate_table_#{SUFFIX[endian]}.bin") do |f|
        t = bitt.load(f, endian: endian)
        str = new_stringio
        bitt.dump(t, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("bone_index_translate_table_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          t = bitt.convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_bone_index_translate_table
    bitt = Class::new(LibBin::Structure) do
      int16 :first_level, length: 16
      int16 :second_level, length: 16, sequence: true, count: 16, condition: "first_level[__iterator] != -1"
      int16 :third_level, length: 16, sequence: true, count: "second_level.length * 16",
            condition: "second_level[__iterator/16] && second_level[__iterator/16][__iterator%16] != -1"
    end

    bone_index_translate_helper(bitt)
  end

  def test_bone_index_translate_table2
    bitt = Class::new(LibBin::Structure) do
      int16 :offsets, length: 16

      def __size(previous_offset: 0, parent: nil, index: nil)
        sz = super()
        if @second_levels
          @second_levels.each { |e|
            sz += e.__size(previous_offset: previous_offset, parent: parent, index: index)
          }
        end
        if @third_levels
          @third_levels.each { |e|
            sz += e.__size(previous_offset: previous_offset, parent: parent, index: index)
          }
        end
        sz
      end

      def __convert(input, output, input_endian: nil, output_endian: nil, parent: nil, index: nil, level: 1)
        input_big = LibBin.resolve_endian_big(input_endian)
        output_big = output_endian.nil? ? !input_big : LibBin.resolve_endian_big(output_endian)
        __set_convert_state(input, output, input_big, output_big, parent, index)
        __convert_fields
        if level == 1
          @second_levels = []
          @offsets.each { |o|
            if o != -1
              t = self.class::new
              t.__convert(input, output, input_endian: input_endian, output_endian: output_endian, parent: self, index: nil, level: level+1)
              @second_levels.push t
            end
          }
          @third_levels = []
          @second_levels.each { |l|
            l.offsets.each { |o|
              if o != -1
                t = self.class::new
                t.__convert(input, output, input_endian: input_endian, output_endian: output_endian, parent: self, index: nil, level: level+2)
                @third_levels.push t
              end
            }
          }
        else
          @second_levels = nil
          @third_levels = nil
        end
        __unset_convert_state
        self
      end

      def __load(input, endian: nil, parent: nil, index: nil, level: 1)
        input_big = LibBin.resolve_endian_big(endian)
        __set_load_state(input, input_big, parent, index)
        __load_fields
        if level == 1
          @second_levels = []
          @offsets.each { |o|
            if o != -1
              t = self.class::new
              t.__load(input, endian: endian, parent: self, index: nil, level: level+1)
              @second_levels.push t
            end
          }
          @third_levels = []
          @second_levels.each { |l|
            l.offsets.each { |o|
              if o != -1
                t = self.class::new
                t.__load(input, endian: endian, parent: self, index: nil, level: level+2)
                @third_levels.push t
              end
            }
          }
        else
          @second_levels = nil
          @third_levels = nil
        end
        __unset_load_state
        self
      end

      def __dump(output, endian: nil, parent: nil, index: nil, level: 1)
        output_big = LibBin.resolve_endian_big(endian)
        __set_dump_state(output, output_big, parent, index)
        __dump_fields
        if @second_levels
          @second_levels.each { |e|
            e.__dump(output, endian: endian, parent: self, index: nil, level: level+1)
          }
        end
        if @third_levels
          @third_levels.each { |e|
            e.__dump(output, endian: endian, parent: self, index: nil, level: level+2)
          }
        end
        __unset_dump_state
      end

    end

    bone_index_translate_helper(bitt)
  end

  def enum_helper(enums)
    [:little, :big].each { |endian|
      open_bin("enum_#{SUFFIX[endian]}.bin") do |f|
        e = enums.load(f, endian: endian)
        assert_equal([:ONE, :TWO, 3, :FOUR, :FIVE, :SIX, :SEVEN], e.short)
        assert_equal(:EIGHT, e.short2)
        assert_equal([:ONE, :TWO], e.def)
        assert_equal([:ONE, :TWO, :THREE, :FOUR, :FIVE, :SIX, :SEVEN, :EIGHT], e.byte)
        assert_equal(:ONE, e.short_big)
        assert_equal(:ONE, e.short_little)
        str = new_stringio
        enums.dump(e, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("enum_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          enums.convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

  def test_enum
    enums = Class::new(LibBin::Structure) do
      enum :short, :int16, {ONE: 1, TWO: 2, FOOR: 4, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}, length: 7
      enum :short2, :int16, {ONE: 1, TWO: 2, FOOR: 4, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}
      enum :def, :int32, {ONE: 1, TWO: 2}, length: 2
      enum :byte, :int8, {ONE: 1, TWO: 2, THREE: 3, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}, length: 8
      enum :short_big, :int16_be, {ONE: 1}
      enum :short_little, :int16_le, {ONE: 1}
    end

    enum_helper(enums)
  end

  def test_enum2
    e1 = Class::new(LibBin::Enum) do |c|
      c.type = LibBin::Structure::Int16
      c.map = {ONE: 1, TWO: 2, FOOR: 4, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}
    end
    e2 = Class::new(LibBin::Enum) do
      self.map = {ONE: 1, TWO: 2}
    end
    e3 = Class::new(LibBin::Enum) do
      self.type = :int8
      self.map = {ONE: 1, TWO: 2, THREE: 3, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}
    end
    e4 = Class::new(LibBin::Enum) do |c|
      c.type = LibBin::Structure::Int16_BE
      c.map = {ONE: 1, TWO: 2, FOOR: 4, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}
    end
    e5 = Class::new(LibBin::Enum) do |c|
      c.type = LibBin::Structure::Int16_LE
      c.map = {ONE: 1, TWO: 2, FOOR: 4, FOUR: 4, FIVE: 5, SIX: 6, SEVEN: 7, EIGHT: 8}
    end
    enums = Class::new(LibBin::Structure) do
      field :short, e1, length: 7
      field :short2, e1
      field :def, e2, length: 2
      field :byte, e3, length: 8
      field :short_big, e4
      field :short_little, e5
    end

    enum_helper(enums)
  end

  def bitfield_helper(bitfields)
    str_le = new_stringio
    str_be = new_stringio
    vals = [0b00001001011_011_10,
            0b10001001011_011_11,
            0b10001001011_011_11,
            0xff012345,
            0xff812345,
            0xff812345,
            0xff012345,
            0xff012345,
           ]
    str_le.write vals.pack("S<3L<3L>1L<1")
    str_be.write vals.pack("S>3L>3L>1L<1")
    str_le.rewind
    str_be.rewind
    files = { little: str_le, big: str_be }
    [:little, :big].each { |endian|
      f = files[endian]
      b = bitfields.load(f, endian: endian)
      assert_equal(2, b.b1[0].a)
      assert_equal(3, b.b1[0].b)
      assert_equal(75, b.b1[0].c)
      assert_equal(3, b.b1[1].a)
      assert_equal(3, b.b1[1].b)
      assert_equal(1099, b.b1[1].c)
      assert_equal(-1, b.b2.a)
      assert_equal(3, b.b2.b)
      assert_equal(-949, b.b2.c)
      assert_equal(0x012345, b.b3[0].a)
      assert_equal(-8314043, b.b3[1].a)
      assert_equal(0x812345, b.b4.a)
      assert_equal(0x012345, b.b5.a)
      assert_equal(0x012345, b.b6.a)
      str = new_stringio
      bitfields.dump(b, str, endian: endian)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
      g = files[OTHER_ENDIAN[endian]]
      str = new_stringio
      f.rewind
      bitfields.convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
      str.rewind
      assert_equal(g.read, str.read)
      f.rewind
      g.rewind
    }
  end

  def test_bitfield
    bitfields = Class::new(LibBin::Structure) do
      bitfield :b1, :uint16, { a: 2, b: 3, c: 11 }, length: 2
      bitfield :b2, :int16, { a: 2, b: 3, c: 11 }
      bitfield :b3, :int32, { a: 24 }, length: 2
      bitfield :b4, :uint32, { a: 24 }
      bitfield :b5, :uint32_be, { a: 24 }
      bitfield :b6, :uint32_le, { a: 24 }
    end
    bitfield_helper bitfields
  end

  def test_bitfield2
    b1 = Class::new(LibBin::Bitfield) do |c|
      c.type = LibBin::Structure::UInt16
      c.map = { a: 2, b: 3, c: 11 }
    end
    b2 = Class::new(LibBin::Bitfield) do
      self.type = :int16
      self.map = { a: 2, b: 3, c: 11 }
    end
    b3 = Class::new(LibBin::Bitfield) do
      self.type = LibBin::Structure::Int32
      self.map = { a: 24 }
    end
    b4 = Class::new(LibBin::Bitfield) do
      self.map = { a: 24 }
    end
    b5 = Class::new(LibBin::Bitfield) do
      self.type = LibBin::Structure::Int32_BE
      self.map = { a: 24 }
    end
    b6 = Class::new(LibBin::Bitfield) do
      self.type = LibBin::Structure::Int32_LE
      self.map = { a: 24 }
    end
    bitfields = Class::new(LibBin::Structure) do
      field :b1, b1, length: 2
      field :b2, b2
      field :b3, b3, length: 2
      field :b4, b4
      field :b5, b5
      field :b6, b6
    end
    bitfield_helper bitfields
  end

  def test_align
    a1 = Class::new(LibBin::Structure) do
      int16 :a
      uint32 :b, align: true
    end
    a2 = Class::new(LibBin::Structure) do
      int16 :a
      uint32 :b, align: true
      set_always_align(true)
    end
    a3 = Class::new(LibBin::Structure) do
      field :a, a1
      int16 :b
      field :c, a2
    end

    str_le = new_stringio
    str_be = new_stringio
    vals = [1, 0, 2, 3, 0, 4, 0, 5]
    str_le.write vals.pack("S<2L<S<4L<")
    str_be.write vals.pack("S>2L>S>4L>")
    str_le.rewind
    str_be.rewind
    files = { little: str_le, big: str_be }
    [:little, :big].each { |endian|
      f = files[endian]
      al = a3.load(f, endian: endian)
      assert_equal(1, al.a.a)
      assert_equal(2, al.a.b)
      assert_equal(3, al.b)
      assert_equal(4, al.c.a)
      assert_equal(5, al.c.b)
      str = new_stringio
      a3.dump(al, str, endian: endian)
      f.rewind
      str.rewind
      assert_equal(f.read, str.read)
      g = files[OTHER_ENDIAN[endian]]
      str = new_stringio
      f.rewind
      a3.convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
      str.rewind
      assert_equal(g.read, str.read)
      f.rewind
      g.rewind
    }
  end

  def test_inactive_condition_skips_offset_and_align
    # Inactive conditional fields (both static and sequence) must not evaluate
    # offset or seek/align the stream (e.g., union float bits > 2^31-1 on Windows LLP64).
    c = Class::new(LibBin::Structure) do
      uint8 :flag
      uint32 :skipped_static, condition: 'flag == 1', offset: proc { raise "should not evaluate offset" }
      uint32 :skipped_aligned, condition: 'flag == 1', align: true
      uint8 :next_byte
      uint32 :offsets, length: 2
      uint16 :items, count: 2, sequence: true,
             condition: '__iterator == 1',
             offset: proc { offsets[__iterator] }
    end

    # offsets[0] is 0xbf800000 (-1.0f, > LONG_MAX on 64-bit Windows); offsets[1] is 10
    raw = [0, 0x55, 0xbf800000, 10, 0x1234].pack("CCV2v")
    s = c::load(StringIO.new(raw), endian: :little)
    assert_equal(0, s.flag)
    assert_nil(s.skipped_static)
    assert_nil(s.skipped_aligned)
    assert_equal(0x55, s.next_byte)
    assert_equal([nil, 0x1234], s.items)

    out = new_stringio
    c::dump(s, out, endian: :little)
    assert_equal(raw, out.string)
  end

  def test_example
    [:big, :little].each { |endian|
      open_bin("motion_#{SUFFIX[endian]}.bin") do |f|
        mot = MOT2File.load(f, endian: endian)
        str = new_stringio
        MOT2File.dump(mot, str, endian: endian)
        f.rewind
        str.rewind
        assert_equal(f.read, str.read)
        open_bin("motion_#{SUFFIX[OTHER_ENDIAN[endian]]}.bin") do |g|
          str = new_stringio
          f.rewind
          mot = MOT2File.convert(f, str, input_endian: endian, output_endian: OTHER_ENDIAN[endian])
          str.rewind
          assert_equal(g.read, str.read)
        end
      end
    }
  end

end
