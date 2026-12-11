module LibBin

  # @abstract A parent class that represents a bitfield that is
  # loading integers as an instance of itself.
  # User should inherit this base class.
  # @example
  #   class Flags < LibBin::Bitfield
  #     type :uint16
  #     bit_order :msb
  #     map active: :bool, level: 7, mode: 8
  #   end
  class Bitfield
    UNSET = Object.new.freeze
    private_constant :UNSET

    class << self
      # Signedness of the underlying type
      attr_reader :signed

      # Get or set the bit packing order (+:lsb+ or +:msb+).
      # @param val [:lsb, :msb] optional order to set
      # @return [:lsb, :msb, nil, self] current order when called with no arguments, or +self+ when setting
      def bit_order(val = UNSET)
        return (defined?(@bit_order) ? @bit_order : nil) if val.equal?(UNSET)
        self.bit_order = val
        self
      end

      # Set the bit packing order (:lsb or :msb)
      def bit_order=(order)
        unless order == :lsb || order == :msb
          raise ArgumentError, "bit_order must be :lsb or :msb (got #{order.inspect})"
        end
        if order == :msb && defined?(@map) && @map
          validate_msb_width!(@map.values.collect(&:first).select { |bits| bits > 0 }.sum)
        end
        @bit_order = order
        compile_fast_accessors! if defined?(@map) && @map
        order
      end

      # Get or set the underlying integer type (Class or scalar Symbol such as +:uint32+).
      # @param val [Class, Symbol] optional type to set
      # @return [Class, nil, self] current type when called with no arguments, or +self+ when setting
      def type(val = UNSET)
        return (defined?(@type) ? @type : nil) if val.equal?(UNSET)
        self.type = val
        self
      end

      # Set the underlying integer type (Class or scalar Symbol such as :uint32).
      def type=(type)
        resolved = Structure.resolve_type(type)
        unless resolved.is_a?(Class) && resolved.respond_to?(:size) &&
               resolved.name.split('::').last.match?(/\AU?Int(?:8|16|32|64)(?:_[LB]E)?\z/)
          raise ArgumentError, "unsupported bitfield type #{type.inspect}"
        end
        @type = resolved
        @signed = !resolved.name.split('::').last.start_with?("U")
        compile_fast_accessors! if defined?(@map) && @map
        resolved
      end

      # Get or set the bitfield's field names and bit specs.
      # Accepts either keyword-style pairs (+map active: :bool, level: 7+) or a Hash (+map({ active: :bool, level: 7 })+).
      # @param val [Hash] optional bit specifications to set
      # @return [Hash, nil, self] current parsed map when called with no arguments, or +self+ when setting
      def map(val = UNSET)
        return (defined?(@map) ? @map : nil) if val.equal?(UNSET)
        self.map = val
        self
      end

      # Set the bitfield's field names and bit specs.
      # Creates accessors for fields of this class.
      def map=(m)
        raise "map already set" if defined?(@map) && @map
        parsed = {}
        enums = []
        used = 0
        m.each do |k, spec|
          bits, field_signed, is_bool, enum_class = parse_bit_spec(k, spec)
          raise ArgumentError, "bit count must be a non-negative Integer: #{bits.inspect}" unless bits.is_a?(Integer) && bits >= 0
          used += bits if bits > 0
          enum_idx = nil
          if enum_class
            enum_idx = enums.length
            enums << enum_class
          end
          parsed[k] = [bits, k.to_sym, :"#{k}=", field_signed, is_bool, enum_class, enum_idx].freeze
        end
        validate_msb_width!(used) if defined?(@bit_order) && @bit_order == :msb
        parsed.freeze
        enums.freeze
        if defined?(Ractor) && parsed.all? { |k, v| Ractor.shareable?(k) && Ractor.shareable?(v) }
          Ractor.make_shareable(parsed)
        end
        if defined?(Ractor) && enums.all? { |e| Ractor.shareable?(e) }
          Ractor.make_shareable(enums)
        end
        @map = parsed
        @__enums = enums
        @compiling_accessors = true
        begin
          parsed.each do |k, (_, _, _, _, is_bool, _, _)|
            if is_bool
              attr_reader k
              alias_method :"#{k}?", k
              if k.to_s.match?(/\A[a-zA-Z_][a-zA-Z0-9_]*\z/)
                class_eval(<<~RUBY, __FILE__, __LINE__ + 1)
                  def #{k}=(v)
                    unless true.equal?(v) || false.equal?(v)
                      raise TypeError, "#{k} requires true or false (got \#{v.inspect})"
                    end
                    @#{k} = v
                  end
                RUBY
              else
                ivar = :"@#{k}"
                define_method(:"#{k}=") do |v|
                  unless true.equal?(v) || false.equal?(v)
                    raise TypeError, "#{k} requires true or false (got #{v.inspect})"
                  end
                  instance_variable_set(ivar, v)
                end
              end
            else
              attr_accessor k
            end
          end
        ensure
          @compiling_accessors = false
        end
        compile_fast_accessors!
        m
      end

      # @!visibility private
      def __enum_at(idx)
        @__enums[idx]
      end

      # @!visibility private
      def inherited(subclass)
        subclass.instance_variable_set(:@type, (defined?(@type) && @type) ? @type : LibBin::UInt32)
        subclass.instance_variable_set(:@signed, defined?(@signed) ? @signed : false)
        subclass.instance_variable_set(:@bit_order, (defined?(@bit_order) && @bit_order) ? @bit_order : :lsb)
      end

      # @!visibility private
      def singleton_method_added(mid)
        Structure.__bump_override_gen
        super
      end

      # @!visibility private
      def method_added(mid)
        super
        return if defined?(@compiling_accessors) && @compiling_accessors

        Structure.__bump_override_gen
        if mid == :initialize
          @custom_initialize = true
          return
        end
        return unless defined?(@map) && @map
        return unless @map.any? { |_, (_, g, s, _, _, _, _)| g == mid || s == mid }

        @custom_accessors = true
        return unless defined?(@compiled_fast) && @compiled_fast

        @compiling_accessors = true
        begin
          %i[__set_value __get_value __remainder=].each { |m| remove_method(m) if method_defined?(m, false) }
          alias_method :__set_value, :__set_value_generic
          alias_method :__get_value, :__get_value_generic
          alias_method :__remainder=, :__remainder_generic=
          @compiled_fast = false
        ensure
          @compiling_accessors = false
        end
      end

      private

      def compile_fast_accessors!
        return unless defined?(@map) && @map
        return if defined?(@custom_accessors) && @custom_accessors
        return unless @map.keys.all? { |k| k.to_s.match?(/\A[a-zA-Z_][a-zA-Z0-9_]*\z/) }

        num_bits = @type.size * 8
        full_mask = (1 << num_bits) - 1
        default_signed = !!@signed
        msb = (defined?(@bit_order) && @bit_order == :msb)
        cursor = msb ? num_bits : 0

        used = 0
        set_lines = ["uval = val & #{full_mask}"]
        get_lines = ["val = 0"]
        init_lines = ["@__remainder = 0"]

        @map.each do |k, (bits, _, _, field_signed, is_bool, enum_class, enum_idx)|
          init_lines << (is_bool ? "@#{k} = false" : "@#{k} = nil")
          next if bits <= 0

          used += bits
          if msb
            cursor -= bits
            shift = cursor
          else
            shift = cursor
            cursor += bits
          end
          mask = (1 << bits) - 1
          shifted_expr = shift == 0 ? "uval" : "(uval >> #{shift})"

          if is_bool
            set_lines << "@#{k} = (#{shifted_expr} & #{mask}) != 0"
            get_lines << %Q{if true.equal?(@#{k}); val |= (1 << #{shift}); elsif !false.equal?(@#{k}); raise TypeError, "#{k} requires true or false (got \#{@#{k}.inspect})"; end}
          else
            use_signed = field_signed.nil? ? default_signed : field_signed
            if enum_class
              if use_signed
                f_sign = 1 << (bits - 1)
                f_wrap = 1 << bits
                set_lines << "tmp = #{shifted_expr} & #{mask}; tmp -= #{f_wrap} if tmp >= #{f_sign}; @#{k} = self.class.__enum_at(#{enum_idx}).decode(tmp)"
              else
                set_lines << "@#{k} = self.class.__enum_at(#{enum_idx}).decode(#{shifted_expr} & #{mask})"
              end
              masked_raw = "(self.class.__enum_at(#{enum_idx}).encode(@#{k}) & #{mask})"
            else
              if use_signed
                f_sign = 1 << (bits - 1)
                f_wrap = 1 << bits
                set_lines << "tmp = #{shifted_expr} & #{mask}; @#{k} = tmp >= #{f_sign} ? tmp - #{f_wrap} : tmp"
              else
                set_lines << "@#{k} = #{shifted_expr} & #{mask}"
              end
              masked_raw = "(@#{k} & #{mask})"
            end
            get_lines << (shift == 0 ? "val |= #{masked_raw}" : "val |= (#{masked_raw} << #{shift})")
          end
        end

        rem_bits = num_bits - used
        if rem_bits > 0
          raw_rem_mask = (1 << rem_bits) - 1
          rem_mask = msb ? raw_rem_mask : (raw_rem_mask << used)
          set_lines << "@__remainder = uval & #{rem_mask}"
          rem_body = "v &= #{rem_mask} if v != 0; @__remainder = v"
        else
          set_lines << "@__remainder = 0"
          rem_body = "@__remainder = 0"
        end

        get_lines << "val |= @__remainder"
        if default_signed
          t_sign = 1 << (num_bits - 1)
          t_wrap = 1 << num_bits
          get_lines << "val -= #{t_wrap} if val >= #{t_sign}"
        end
        get_lines << "val"

        custom_init = (defined?(@custom_initialize) && @custom_initialize) ||
                      instance_method(:initialize).owner != Bitfield

        @compiling_accessors = true
        begin
          methods_to_define = %i[__set_value __get_value __remainder=]
          methods_to_define << :initialize unless custom_init
          methods_to_define.each { |m| remove_method(m) if method_defined?(m, false) }
          code = +""
          unless custom_init
            code << "def initialize\n  #{init_lines.join("\n  ")}\nend\n"
          end
          code << "def __set_value(val)\n  #{set_lines.join("\n  ")}\nend\n"
          code << "def __get_value\n  #{get_lines.join("\n  ")}\nend\n"
          code << "def __remainder=(v)\n  #{rem_body}\nend\n"
          class_eval(code, __FILE__, __LINE__ + 1)
          @compiled_fast = true
        ensure
          @compiling_accessors = false
        end
      end

      def validate_msb_width!(used)
        num_bits = @type.size * 8
        return unless used > num_bits

        raise ArgumentError, "bitfield map (#{used} bits) exceeds #{@type} (#{num_bits} bits)"
      end

      def parse_bit_spec(k, spec)
        case spec
        when Integer
          if spec == 1
            [1, false, true, nil]
          else
            [spec, nil, false, nil]
          end
        when :bool
          [1, false, true, nil]
        when Array
          unless spec.length == 2 && spec[0].is_a?(Integer) && spec[0] >= 0
            raise ArgumentError, "unsupported bitfield array spec for #{k.inspect}: #{spec.inspect}"
          end
          bits, target = spec
          case target
          when :uint
            [bits, false, false, nil]
          when :int
            [bits, true, false, nil]
          else
            unless target.is_a?(Class) && target < LibBin::Enum
              raise ArgumentError, "unsupported bitfield array spec for #{k.inspect}: #{spec.inspect}"
            end
            [bits, nil, false, target]
          end
        when Hash
          enum_class = spec[:enum]
          has_bool = spec.key?(:bool) || spec[:type] == :bool
          explicit_bool = spec[:bool] == true || spec[:type] == :bool
          if enum_class
            unless enum_class.is_a?(Class) && enum_class < LibBin::Enum
              raise ArgumentError, "bitfield :enum for #{k.inspect} must be a LibBin::Enum subclass"
            end
            raise ArgumentError, "bitfield entry #{k.inspect} cannot be both :bool and :enum" if explicit_bool
          end
          if explicit_bool && spec.key?(:signed)
            raise ArgumentError, "boolean bitfield entry #{k.inspect} cannot specify :signed"
          end
          if spec.key?(:bits)
            bits = spec[:bits]
          elsif explicit_bool
            bits = 1
          else
            raise ArgumentError, "bitfield entry #{k.inspect} missing :bits"
          end
          is_bool =
            if enum_class || spec[:type] == :uint || spec[:type] == :int || spec.key?(:signed)
              false
            elsif has_bool
              explicit_bool
            else
              bits == 1
            end
          raise ArgumentError, "boolean bitfield entry #{k.inspect} must be 1 bit" if is_bool && bits != 1
          field_signed =
            if is_bool
              false
            elsif spec[:type] == :int
              true
            elsif spec[:type] == :uint
              false
            elsif spec.key?(:signed)
              !!spec[:signed]
            else
              nil
            end
          [bits, field_signed, is_bool, enum_class]
        else
          raise ArgumentError, "unsupported bitfield spec for #{k.inspect}: #{spec.inspect}"
        end
      end

      def wrap_value(val, length)
        init_owner = instance_method(:initialize).owner
        use_alloc = (init_owner == Bitfield) ||
                    (defined?(@compiled_fast) && @compiled_fast && !(defined?(@custom_initialize) && @custom_initialize) && init_owner == self)
        if length
          val.collect do |elem|
            bf = use_alloc ? allocate : self.new
            bf.__set_value(elem)
            bf
          end
        else
          bf = use_alloc ? allocate : self.new
          bf.__set_value(val)
          bf
        end
      end
    end

    # Unused bits of underlying value
    attr_reader :__remainder

    # Set only the unused bits of the underlying value
    def __remainder_generic=(v)
      if v != 0
        num_bits = self.class.type.size * 8
        num_used_bits = self.class.map.values.collect(&:first).select { |bits| bits > 0 }.sum
        if num_used_bits < num_bits
          mask = (1 << (num_bits - num_used_bits)) - 1
          v &= (self.class.bit_order == :msb ? mask : (mask << num_used_bits))
        else
          v = 0
        end
      end
      @__remainder = v
    end
    alias __remainder= __remainder_generic=

    # @!visibility private
    def initialize
      @__remainder = 0
      if (m = self.class.map)
        m.each do |k, (_, _, _, _, is_bool, _, _)|
          instance_variable_set(:"@#{k}", false) if is_bool
        end
      end
    end

    # @!visibility private
    def __set_value_generic(val)
      num_bits = self.class.type.size * 8
      uval = val & ((1 << num_bits) - 1)
      default_signed = self.class.signed
      msb = self.class.bit_order == :msb
      cursor = msb ? num_bits : 0
      self.class.map.each do |_, (bits, _, s, field_signed, is_bool, enum_class, _)|
        next if bits <= 0
        if msb
          cursor -= bits
          shift = cursor
        else
          shift = cursor
          cursor += bits
        end
        tmp = (uval >> shift) & ((1 << bits) - 1)
        uval ^= tmp << shift
        if is_bool
          send(s, tmp != 0)
        else
          use_signed = field_signed.nil? ? default_signed : field_signed
          tmp -= (1 << bits) if use_signed && tmp >= (1 << (bits - 1))
          send(s, enum_class ? enum_class.decode(tmp) : tmp)
        end
      end
      @__remainder = uval
    end
    alias __set_value __set_value_generic

    # @!visibility private
    def __get_value_generic
      num_bits = self.class.type.size * 8
      val = 0
      msb = self.class.bit_order == :msb
      cursor = msb ? num_bits : 0
      self.class.map.each do |k, (bits, g, _, _, is_bool, enum_class, _)|
        next if bits <= 0
        if msb
          cursor -= bits
          shift = cursor
        else
          shift = cursor
          cursor += bits
        end
        raw = send(g)
        if is_bool
          unless true.equal?(raw) || false.equal?(raw)
            raise TypeError, "#{k} requires true or false (got #{raw.inspect})"
          end
          vbits = raw ? 1 : 0
        else
          enc = enum_class ? enum_class.encode(raw) : raw
          vbits = enc & ((1 << bits) - 1)
        end
        val |= (vbits << shift)
      end
      val |= @__remainder
      if self.class.signed
        val -= (1 << num_bits) if val >= (1 << (num_bits - 1))
      end
      val
    end
    alias __get_value __get_value_generic

    # Returns the underlying type +always_align+ property
    def self.always_align
      @type.always_align
    end

    # Returns the underlying type +align+ property
    def self.align
      @type.align
    end

    # Forwards the call to the underlying type
    def self.size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
      @type.size(value, previous_offset: previous_offset, length: length, parent: parent, index: index)
    end

    # Forwards the call to the underlying type
    def self.shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
      @type.shape(value, previous_offset: previous_offset, kind: kind, length: length, parent: parent, index: index)
    end

    # Load a {Bitfield} from +input+, and return it.
    # @param input [IO, String] the stream or binary string to load the field from.
    # @param endian [:little, :big, nil] the endianness of +input+.
    # @param length [Integer, :eof, nil] vector length if loading an array.
    # @param offset [Integer, nil] byte offset to seek before loading.
    # @param limit [Integer, nil] maximum bytes readable from +input+.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [Bitfield,Array<Bitfield>]
    def self.load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
      wrap_value(@type.load(input, endian: endian, length: length, offset: offset, limit: limit, parent: parent, index: index), length)
    end

    # Convert a {Bitfield} by loading it from +input+ and
    # dumping it to +output+. Returns the loaded field.
    # @param input [IO, String] the stream or binary string to load the field from.
    # @param output [IO] the stream to dump the field to.
    # @param input_endian [:little, :big, nil] the endianness of +input+.
    # @param output_endian [:little, :big, nil] the endianness of +output+.
    # @param length [Integer, :eof, nil] vector length if converting an array.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [Bitfield,Array<Bitfield>]
    def self.convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
      wrap_value(@type.convert(input, output, input_endian: input_endian, output_endian: output_endian, length: length, parent: parent, index: index), length)
    end

    # Dump a {Bitfield} to +output+.
    # @param value [Bitfield, Array<Bitfield>] value(s) to dump.
    # @param output [IO] the stream to dump the field to.
    # @param endian [:little, :big, nil] the endianness of +output+.
    # @param length [Integer, :eof, nil] vector length if dumping an array.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [nil]
    def self.dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
      v =
        if length == :eof
          value.collect(&:__get_value)
        elsif length
          Array.new(length) { |i| value[i].__get_value }
        else
          value.__get_value
        end
      @type.dump(v, output, endian: endian, length: length, parent: parent, index: index)
    end
  end

  class Structure
    # Create a new field of a type inheriting from {LibBin::Bitfield} and name +name+.
    # See {field} for more options.
    # @param name [Symbol,String] name of the field.
    # @param type [Symbol,Class] underlying integer type (e.g. +:uint32+ or +LibBin::UInt32+).
    # @param map [Hash] bitfield field names and bit specifications.
    # @param bit_order [:lsb, :msb] bit packing order.
    # @return self
    def self.bitfield(name, type, map, bit_order: :lsb, **opts)
      klass = Class.new(LibBin::Bitfield) do |c|
        c.type = type
        c.bit_order = bit_order
        c.map = map
      end
      self.field(name, klass, **opts)
    end
  end
end
