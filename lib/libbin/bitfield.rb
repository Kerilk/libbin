module LibBin
  class Structure

    # @abstract A parent class that represents a bitfield that is
    # loading integers as an instance of itself.
    # User should inherit this base class.
    class Bitfield
      class << self
        # Bitfield's field names and bit specifications
        attr_reader :map
        # Signedness of the underlying type
        attr_reader :signed
        # Underlying type
        attr_reader :type
        # Bit packing order (:lsb or :msb)
        attr_reader :bit_order

        # Set the bit packing order (:lsb or :msb)
        def bit_order=(order)
          unless order == :lsb || order == :msb
            raise ArgumentError, "bit_order must be :lsb or :msb (got #{order.inspect})"
          end
          if order == :msb && defined?(@map) && @map
            validate_msb_width!(@map.values.collect(&:first).select { |bits| bits > 0 }.sum)
          end
          @bit_order = order
        end
        alias set_bit_order bit_order=

        # Set the size and signedness of the underlying type
        def set_type_size(sz, signed = false, big = nil)
          tname = "#{signed ? "" : "U"}Int#{sz}"
          tname << (big ? "_BE" : "_LE") unless big.nil?
          begin
            t = Structure.const_get(tname)
          rescue NameError
            raise "unsupported bitfield type #{tname}"
          end
          @type = t
          @signed = signed
          sz
        end

        # Set the underlying type
        def type=(type)
          @type = type
          @signed = type.name.split('::').last[0] != "U"
          type
        end
        alias set_type type=

        # Set the bitfield's field names and bit specs.
        # Creates accessors for fields of this class.
        def map=(m)
          raise "map already set" if defined?(@map) && @map
          parsed = {}
          used = 0
          m.each do |k, spec|
            bits, field_signed, is_bool = parse_bit_spec(k, spec)
            raise ArgumentError, "bit count must be a non-negative Integer: #{bits.inspect}" unless bits.is_a?(Integer) && bits >= 0
            used += bits if bits > 0
            parsed[k] = [bits, k.to_sym, :"#{k}=", field_signed, is_bool].freeze
          end
          validate_msb_width!(used) if defined?(@bit_order) && @bit_order == :msb
          parsed.freeze
          if defined?(Ractor) && parsed.all? { |k, v| Ractor.shareable?(k) && Ractor.shareable?(v) }
            Ractor.make_shareable(parsed)
          end
          @map = parsed
          parsed.each do |k, (_, _, _, _, is_bool)|
            attr_accessor k
            alias_method :"#{k}?", k if is_bool
          end
          m
        end
        alias set_map map=

        # @!visibility private
        def inherited(subclass)
          subclass.instance_variable_set(:@type, (defined?(@type) && @type) ? @type : UInt32)
          subclass.instance_variable_set(:@signed, defined?(@signed) ? @signed : false)
          subclass.instance_variable_set(:@bit_order, (defined?(@bit_order) && @bit_order) ? @bit_order : :lsb)
        end

        private

        def validate_msb_width!(used)
          num_bits = @type.size * 8
          return unless used > num_bits

          raise ArgumentError, "bitfield map (#{used} bits) exceeds #{@type} (#{num_bits} bits)"
        end

        def parse_bit_spec(k, spec)
          case spec
          when Integer
            [spec, nil, false]
          when :bool
            [1, false, true]
          when Hash
            is_bool = !!(spec[:bool] || spec[:type] == :bool)
            if spec.key?(:bits)
              bits = spec[:bits]
            elsif is_bool
              bits = 1
            else
              raise ArgumentError, "bitfield entry #{k.inspect} missing :bits"
            end
            raise ArgumentError, "boolean bitfield entry #{k.inspect} must be 1 bit" if is_bool && bits != 1
            field_signed = spec.key?(:signed) ? !!spec[:signed] : (is_bool ? false : nil)
            [bits, field_signed, is_bool]
          else
            raise ArgumentError, "unsupported bitfield spec for #{k.inspect}: #{spec.inspect}"
          end
        end

        def wrap_value(val, length)
          if length
            val.collect { |elem| bf = self.new; bf.__set_value(elem); bf }
          else
            bf = self.new
            bf.__set_value(val)
            bf
          end
        end
      end

      # Unused bits of underlying value
      attr_reader :__remainder

      # Set only the unused bits of the underlying value
      def __remainder=(v) # only keep relevant bits of the remainder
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

      # @!visibility private
      def initialize
        @__remainder = 0
      end

      # @!visibility private
      def __set_value(val)
        num_bits = self.class.type.size * 8
        uval = val & ((1 << num_bits) - 1)
        default_signed = self.class.signed
        msb = self.class.bit_order == :msb
        cursor = msb ? num_bits : 0
        self.class.map.each do |_, (bits, _, s, field_signed, is_bool)|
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
            send(s, tmp)
          end
        end
        @__remainder = uval
      end

      # @!visibility private
      def __get_value
        num_bits = self.class.type.size * 8
        val = 0
        msb = self.class.bit_order == :msb
        cursor = msb ? num_bits : 0
        self.class.map.each do |_, (bits, g, _, _, is_bool)|
          next if bits <= 0
          if msb
            cursor -= bits
            shift = cursor
          else
            shift = cursor
            cursor += bits
          end
          raw = send(g)
          vbits = is_bool ? ((raw && raw != 0) ? 1 : 0) : (raw & ((1 << bits) - 1))
          val |= (vbits << shift)
        end
        val |= @__remainder
        if self.class.signed
          val -= (1 << num_bits) if val >= (1 << (num_bits - 1))
        end
        val
      end

      # Returns the underlying type +always_align+ property
      def self.always_align
        @type.always_align
      end

      # Returns the underlying type +align+ property
      def self.align
        @type.align
      end

      # Forwards the call to the underlying type
      def self.size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
        @type.size(value, previous_offset, parent, index, length)
      end

      # Forwards the call to the underlying type
      def self.shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
        @type.shape(value, previous_offset, parent, index, kind, length)
      end

      # Load a {Bitfield} from +input+, and return it.
      # @param input [IO] the stream to load the field from.
      # @param input_big [Boolean] the endianness of +input+
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Bitfield,Array<Bitfield>] an instance of self, or an
      #   Array if length was specified
      def self.load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        wrap_value(@type.load(input, input_big, parent, index, length), length)
      end

      # Convert a {Bitfield} by loading it from +input+ and
      # dumping it to +output+. Returns the loaded field.
      # @param input [IO] the stream to load the field from.
      # @param output [IO] the stream to dump the field to.
      # @param input_big [Boolean] the endianness of +input+
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Bitfield,Array<Bitfield>] an instance of self, or an
      #   Array if length was specified
      def self.convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
        wrap_value(@type.convert(input, output, input_big, output_big, parent, index, length), length)
      end

      # Dump a {Bitfield} to +output+.
      # @param value [Bitfield, Array<Bitfield>] the Ruby representation
      #   of the type, or the Array representation of the vector if
      #   +length+ is specified.
      # @param output [IO] the stream to dump the field to.
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [nil]
      def self.dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        v = length ? length.times.collect { |i| value[i].__get_value } : value.__get_value
        @type.dump(v, output, output_big, parent, index, length)
      end
    end

    # Create a new field of a type inheriting from {Bitfield} and name +name+.
    # See {field} for more options.
    # @param name [Symbol,String] name of the field.
    # @param map [Hash{Symbol => Integer}] bitfield field names and number of bits.
    # @param size [Integer] size in bits of the underlying integer
    # @param signed [Boolean] signedness of the underlying type
    # @param big [Boolean] endianness of the underlying type
    # @return self
    def self.bitfield(name, map, size: 32, signed: false, big: nil, bit_order: :lsb, **opts)
      klass = Class.new(Bitfield) do |c|
        c.set_type_size(size, signed, big)
        c.set_bit_order(bit_order)
        c.set_map(map)
      end
      self.field(name, klass, **opts)
    end

  end
end
