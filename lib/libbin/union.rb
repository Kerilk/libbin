module LibBin

  # A C-style overlaid binary union sharing a single raw byte buffer among its member fields.
  # Reading any member decodes from the shared buffer; writing re-encodes the prefix and
  # tracks the active member for cross-endian conversion.
  class Union < Structure
    attr_reader :__bytes, :__big
    attr_accessor :__active

    # @!visibility private
    def self.inherited(subclass)
      super
      subclass.instance_variable_set(:@union_size, nil)
    end

    def initialize
      super
      @__bytes = "\x00".b * self.class.union_size
      @__big = (LibBin.default_endian == :big)
      @__active = nil
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
    end

    # @!visibility private
    def __init_from_raw(bytes, big)
      @__bytes = bytes
      @__big = !!big
      @__active = nil
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
      self
    end

    # @!visibility private
    def __flush_dirty
      return unless @__dirty_field
      f = @__dirty_field
      val = @__dirty_val
      init_bytes = @__dirty_init_bytes
      @__dirty_field = nil
      @__dirty_val = nil
      @__dirty_init_bytes = nil
      return if val.nil?
      cur_bytes = __encode_field_bytes(f, val, @__big)
      if init_bytes.nil? || cur_bytes != init_bytes
        __write_prefix_bytes(cur_bytes)
        @__active = f.name.to_sym
      end
    end

    # Define a union member sharing offset 0 (or embed an anonymous {Structure}/{Union} when +name+ is nil).
    def self.field(name, type = FIELD_TYPE_UNSET, length: nil, count: nil, offset: nil,
                   sequence: false, condition: nil, relative_offset: false,
                   align: false, expect: nil, null_offset: 0, byte_size: nil)
      if type.equal?(FIELD_TYPE_UNSET)
        if name.is_a?(Class) && name < LibBin::Structure
          type = name
          name = nil
        else
          raise ArgumentError, "wrong number of arguments (given 1, expected 2)"
        end
      end

      if name.nil?
        unless type.is_a?(Class) && type < LibBin::Structure
          raise ArgumentError, "anonymous Union member must be a LibBin::Structure or LibBin::Union class"
        end
        if count || length
          raise ArgumentError, "anonymous embedded structure/union cannot have count or length"
        end
        hidden = :"__anon_#{@fields.length}"
        self.field(hidden, type, offset: offset, sequence: sequence,
                   condition: condition, relative_offset: relative_offset,
                   align: align, expect: expect, null_offset: null_offset,
                   byte_size: byte_size)
        type.__promoted_accessors.each do |mname|
          msetter = :"#{mname}="
          define_method(mname) do
            send(hidden).public_send(mname)
          end
          define_method(msetter) do |val|
            sub = send(hidden)
            sub.public_send(msetter, val)
            send(:"#{hidden}=", sub)
            val
          end
        end
        return self
      end

      align = resolve_align(type, align)
      f = Field::new(name, type, length, count, offset, sequence,
                     condition, relative_offset, align, expect, null_offset, byte_size)
      set_fields_array(@fields + [f])
      @union_size = nil

      mname = name.to_sym
      define_method(mname) do
        return @__dirty_val if @__dirty_field.equal?(f)
        __flush_dirty
        val, consumed = __decode_field_value(f, @__bytes, @__big)
        if val.is_a?(Structure) || val.is_a?(LibBin::Bitfield) || val.is_a?(Array)
          @__dirty_field = f
          @__dirty_val = val
          @__dirty_init_bytes = consumed
        end
        val
      end

      define_method(:"#{mname}=") do |val|
        @__dirty_field = nil
        @__dirty_val = nil
        @__dirty_init_bytes = nil
        encoded = __encode_field_bytes(f, val, @__big)
        __write_prefix_bytes(encoded)
        @__active = mname
        val
      end
      self
    end

    class << self
      alias register_field field
    end

    # Build a sample instance with nested non-conditional structures populated for static sizing.
    def self.sample_instance(klass)
      inst = klass.new
      klass.fields.each do |fld|
        next unless fld.name && fld.condition.nil?
        ft = fld.type
        if ft.is_a?(Class) && ft <= Union
          cnt = fld.count.is_a?(Integer) ? fld.count : nil
          len = fld.length.is_a?(Integer) ? fld.length : nil
          val = cnt ? Array.new(cnt) { ft.new } : (len ? Array.new(len) { ft.new } : ft.new)
          inst.public_send(:"#{fld.name}=", val)
        elsif ft.is_a?(Class) && ft < Structure
          cnt = fld.count.is_a?(Integer) ? fld.count : nil
          len = fld.length.is_a?(Integer) ? fld.length : nil
          val = cnt ? Array.new(cnt) { sample_instance(ft) } : (len ? Array.new(len) { sample_instance(ft) } : sample_instance(ft))
          inst.public_send(:"#{fld.name}=", val)
        end
      end
      inst
    end
    private_class_method :sample_instance

    # Compute the byte size of one field inside the union.
    def self.field_byte_size(f)
      t = f.type
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc type" if t.is_a?(Proc)
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc length" if f.length.is_a?(Proc)
      raise ArgumentError, "Union member #{f.name} cannot have dynamic Proc count" if f.count.is_a?(Proc)

      elem_size =
        if t.is_a?(Class) && t <= Union
          f.length ? t.union_size * Integer(f.length) : t.union_size
        elsif t.is_a?(Class) && t <= Structure
          base = sample_instance(t).__size
          f.length ? base * Integer(f.length) : base
        else
          t.size(nil, previous_offset: 0, length: f.length)
        end
      cnt = f.count ? Integer(f.count) : 1
      off = f.offset.is_a?(Integer) ? f.offset : 0
      off + elem_size * cnt
    end
    private_class_method :field_byte_size

    # Maximum byte size across all union members.
    # @return [Integer]
    def self.union_size
      return @union_size if defined?(@union_size) && @union_size
      sz = @fields.empty? ? 0 : @fields.map { |f| field_byte_size(f) }.max
      @union_size = sz if !defined?(Ractor) || Ractor.current == Ractor.main
      sz
    end

    # Return the size of the union (or vector of unions).
    def self.size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
      sz = union_size
      return sz unless length
      len = Integer(length)
      raise ArgumentError, "length must be non-negative: #{len}" if len < 0
      sz * len
    end

    # Return a single contiguous shape covering the union (never overlapping member spans).
    def self.shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
      previous_offset ||= 0
      kind ||= DataShape
      sz = union_size
      if length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        return nil if sz == 0 || len == 0
        pos = previous_offset
        shapes = len.times.collect do
          sh = kind.new(pos, pos + sz - 1)
          pos += sz
          sh
        end
        return kind.new(shapes)
      end
      return nil if sz == 0
      kind.new(previous_offset, previous_offset + sz - 1)
    end

    # Instance shape delegate so Structure#__shape treats nested Union as one contiguous span.
    def __shape(previous_offset: 0, parent: nil, index: nil, kind: DataShape)
      self.class.shape(self, previous_offset: previous_offset, kind: kind, parent: parent, index: index)
    end

    # Load a union (or array of unions when +length+ is given).
    def self.load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
      endian_sym = resolve_union_endian(endian)
      ibig = (endian_sym == :big)
      sz = union_size
      if length == :eof
        raw = Str.load(input, endian: endian_sym, length: :eof, offset: offset, limit: limit, parent: parent, index: index)
        return [] if sz == 0
        cnt = raw.bytesize / sz
        return cnt.times.collect do |i|
          new.__init_from_raw(raw.byteslice(i * sz, sz), ibig)
        end
      elsif length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        if len == 0 || sz == 0
          Str.load(input, endian: endian_sym, length: 0, offset: offset, limit: limit, parent: parent, index: index) if offset || limit
          return Array.new(len) { new.__init_from_raw("".b, ibig) }
        end
        raw = Str.load(input, endian: endian_sym, length: sz * len, offset: offset, limit: limit, parent: parent, index: index)
        return len.times.collect do |i|
          new.__init_from_raw(raw.byteslice(i * sz, sz), ibig)
        end
      end
      raw =
        if sz > 0
          Str.load(input, endian: endian_sym, length: sz, offset: offset, limit: limit, parent: parent, index: index)
        else
          Str.load(input, endian: endian_sym, length: 0, offset: offset, limit: limit, parent: parent, index: index) if offset || limit
          "".b
        end
      new.__init_from_raw(raw, ibig)
    end

    # Dump a union (or array of unions when +length+ is given).
    def self.dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
      endian_sym = resolve_union_endian(endian)
      obig = (endian_sym == :big)
      sz = union_size
      if length == :eof
        raise TypeError, "no implicit conversion of #{value.class} into Array" unless value.is_a?(Array)
        if sz > 0 && !value.empty?
          buf = "".b
          value.each { |elem| buf << encode_instance(elem, obig, sz) }
          Str.dump(buf, output, endian: endian_sym, length: sz * value.length, parent: parent, index: index)
        end
      elsif length
        len = Integer(length)
        raise ArgumentError, "length must be non-negative: #{len}" if len < 0
        raise TypeError, "no implicit conversion of #{value.class} into Array" unless value.is_a?(Array)
        raise ArgumentError, "array too short for length: got #{value.length} needed #{len}" if value.length < len
        if sz > 0 && len > 0
          buf = "".b
          len.times { |i| buf << encode_instance(value[i], obig, sz) }
          Str.dump(buf, output, endian: endian_sym, length: sz * len, parent: parent, index: index)
        end
      elsif sz > 0
        buf = encode_instance(value, obig, sz)
        Str.dump(buf, output, endian: endian_sym, length: sz, parent: parent, index: index)
      end
      nil
    end

    # Convert a union between endiannesses.
    def self.convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
      endian_in = resolve_union_endian(input_endian)
      endian_out = output_endian.nil? ? (endian_in == :big ? :little : :big) : resolve_union_endian(output_endian)
      val = load(input, endian: endian_in, length: length, parent: parent, index: index)
      dump(val, output, endian: endian_out, length: length, parent: parent, index: index)
      val
    end

    def self.resolve_union_endian(endian)
      return LibBin.resolve_endian(endian) unless endian.nil?
      self.endian || LibBin.default_endian
    end
    private_class_method :resolve_union_endian

    def self.encode_instance(val, obig, sz)
      return "\x00".b * sz if val.nil?
      val.__flush_dirty
      if val.__big == obig || @fields.empty?
        raw = val.__bytes
        return raw.bytesize == sz ? raw : (raw + "\x00".b * sz).byteslice(0, sz)
      end
      active = val.__active || @fields.first.name.to_sym
      f = @fields.find { |fld| fld.name && fld.name.to_sym == active } || @fields.first
      decoded, _ = val.send(:__decode_field_value, f, val.__bytes, val.__big)
      encoded = val.send(:__encode_field_bytes, f, decoded, obig)
      if encoded.bytesize >= sz
        encoded.byteslice(0, sz)
      else
        encoded + "\x00".b * (sz - encoded.bytesize)
      end
    end
    private_class_method :encode_instance

    private

    def __decode_field_value(f, bytes, big)
      sio = StringIO.new(bytes)
      __set_load_state(sio, endian: big ? :big : :little)
      begin
        val = __load_field(f)
        [val, bytes.byteslice(0, sio.pos)]
      ensure
        __unset_load_state
      end
    end

    def __encode_field_bytes(f, val, big)
      sio = StringIO.new("".b)
      __set_dump_state(sio, endian: big ? :big : :little)
      begin
        __dump_field(val, f)
      ensure
        __unset_dump_state
      end
      sio.string
    end

    def __write_prefix_bytes(encoded)
      sz = self.class.union_size
      @__bytes = "\x00".b * sz unless @__bytes.bytesize >= sz
      n = encoded.bytesize
      @__bytes[0, n] = encoded
    end
  end

end
