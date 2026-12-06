module LibBin
  class Structure

    # @abstract A parent class representing an enumeration that is loading integers as symbols.
    # User should inherit this base class.
    class Enum
      class << self
        # Get the enum map.
        attr_reader :map
        # Signedness of the underlying type.
        attr_reader :signed
        # Get or set the underlying type.
        attr_accessor :type

        # Specify the size of the underlying type.
        def set_type_size(sz, signed = true, big = nil)
          tname = "#{signed ? "" : "U"}Int#{sz}"
          tname << (big ? "_BE" : "_LE") unless big.nil?
          begin
            t = Structure.const_get(tname)
          rescue NameError
            raise "unsupported enum type #{tname}"
          end
          @type = t
          @signed = signed
          sz
        end

        # Get the underlying type size in bytes.
        def type_size
          @type.size
        end

        # Set the enum map.
        # @param m [Hash{Symbol=>Integer}] enum values
        def map=(m)
          map_from = m.dup.freeze
          map_to = m.invert.freeze
          if defined?(Ractor)
            if map_from.all? { |k, v| Ractor.shareable?(k) && Ractor.shareable?(v) }
              Ractor.make_shareable(map_from)
            end
            if map_to.all? { |k, v| Ractor.shareable?(k) && Ractor.shareable?(v) }
              Ractor.make_shareable(map_to)
            end
          end
          @map_to = map_to
          @map_from = @map = map_from
        end
        alias set_map map=

        # Decode a raw integer into an enum symbol (returning +val+ unchanged if unmapped).
        # @param val [Integer, Object] raw integer value
        # @return [Symbol, Integer, Object]
        def decode(val)
          @map_to.fetch(val, val)
        end

        # Encode an enum symbol into its raw integer (returning +val+ unchanged if unmapped).
        # @param val [Symbol, Integer] enum symbol or raw integer
        # @return [Integer]
        def encode(val)
          @map_from.fetch(val, val)
        end

        # @!visibility private
        def inherited(subclass)
          subclass.instance_variable_set(:@type, Int32)
          subclass.instance_variable_set(:@signed, true)
        end

        private

        def decode_value(val, length)
          if length
            val.collect { |elem| @map_to.fetch(elem, elem) }
          else
            @map_to.fetch(val, val)
          end
        end
      end

      # Returns the underlying type +always_align+ property.
      def self.always_align
        @type.always_align
      end

      # Returns the underlying type +align+ property.
      def self.align
        @type.align
      end

      # Forwards the call to the underlying type.
      def self.size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
        @type.size(value, previous_offset, parent, index, length)
      end

      # Forwards the call to the underlying type.
      def self.shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
        @type.shape(value, previous_offset, parent, index, kind, length)
      end

      # Load a field of type {Enum} from +input+, and return it.
      # @param input [IO] the stream to load the field from.
      # @param input_big [Boolean] the endianness of +input+
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Symbol,Integer,Array<Symbol,Integer>] the Ruby
      #   representation of the type, or the Array representation of the
      #   vector if +length+ was specified
      def self.load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
        decode_value(@type.load(input, input_big, parent, index, length), length)
      end

      # Convert a field of class {Enum} by loading it from +input+ and
      # dumping it to +output+. Returns the loaded field.
      # @param input [IO] the stream to load the field from.
      # @param output [IO] the stream to dump the field to.
      # @param input_big [Boolean] the endianness of +input+
      # @param output_big [Boolean] the endianness of +output+.
      # @param parent [Structure] ignored.
      # @param index [Integer] ignored.
      # @param length [Integer] if given the length of the vector. Else
      #   the length is considered to be 1.
      # @return [Symbol,Integer,Array<Symbol,Integer>] the Ruby
      #   representation of the type, or the Array representation of the
      #   vector if +length+ was specified
      def self.convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
        decode_value(@type.convert(input, output, input_big, output_big, parent, index, length), length)
      end

      # Dump a field of class {Enum} to +output+.
      # @param value [Numeric, Array<Numeric>] the Ruby representation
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
        v =
          if length
            length.times.collect { |i| elem = value[i]; @map_from.fetch(elem, elem) }
          else
            @map_from.fetch(value, value)
          end
        @type.dump(v, output, output_big, parent, index, length)
      end
    end

    # Create a new field of a type inheriting from {Enum} and name +name+.
    # See {field} for more options.
    # @param name [Symbol,String] name of the field.
    # @param map [Hash{Symbol => Integer}] enum values.
    # @param size [Integer] size in bits of the underlying integer
    # @param signed [Boolean] signedness of the underlying type
    # @param big [Boolean] endianness of the underlying type
    # @return self
    def self.enum(name, map, size: 32, signed: false, big: nil, **opts)
      klass = Class.new(Enum) do |c|
        c.set_type_size(size, signed, big)
        c.set_map(map)
      end
      self.field(name, klass, **opts)
    end

  end
end
