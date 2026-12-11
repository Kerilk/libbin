module LibBin

  # @abstract A parent class representing an enumeration that is loading integers as symbols.
  # User should inherit this base class.
  # @example
  #   class Kind < LibBin::Enum
  #     type :uint16
  #     map alpha: 1, beta: 2
  #   end
  class Enum
    UNSET = Object.new.freeze
    private_constant :UNSET

    class << self
      # Signedness of the underlying type.
      attr_reader :signed

      # Get or set the underlying integer type (Class or scalar Symbol such as +:uint16+).
      # @param val [Class, Symbol] optional type to set
      # @return [Class, nil, self] current type when called with no arguments, or +self+ when setting
      def type(val = UNSET)
        return (defined?(@type) ? @type : nil) if val.equal?(UNSET)
        self.type = val
        self
      end

      # Set the underlying integer type (Class or scalar Symbol such as :uint16).
      def type=(type)
        resolved = Structure.resolve_type(type)
        unless resolved.is_a?(Class) && resolved.respond_to?(:size) &&
               resolved.name.split('::').last.match?(/\AU?Int(?:8|16|32|64)(?:_[LB]E)?\z/)
          raise ArgumentError, "unsupported enum type #{type.inspect}"
        end
        @type = resolved
        @signed = !resolved.name.split('::').last.start_with?("U")
        resolved
      end

      # Get the underlying type size in bytes.
      def type_size
        @type.size
      end

      # Get or set the enum map.
      # Accepts either keyword-style pairs (+map alpha: 1, beta: 2+) or a Hash (+map({ alpha: 1, beta: 2 })+).
      # @param val [Hash{Symbol=>Integer}] optional mapping to set
      # @return [Hash, nil, self] current map when called with no arguments, or +self+ when setting
      def map(val = UNSET)
        return (defined?(@map) ? @map : nil) if val.equal?(UNSET)
        self.map = val
        self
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
        subclass.instance_variable_set(:@type, LibBin::Int32)
        subclass.instance_variable_set(:@signed, true)
      end

      # @!visibility private
      def singleton_method_added(mid)
        Structure.__bump_override_gen
        super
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
    def self.size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
      @type.size(value, previous_offset: previous_offset, length: length, parent: parent, index: index)
    end

    # Forwards the call to the underlying type.
    def self.shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
      @type.shape(value, previous_offset: previous_offset, kind: kind, length: length, parent: parent, index: index)
    end

    # Load a field of type {Enum} from +input+, and return it.
    # @param input [IO, String] the stream or binary string to load the field from.
    # @param endian [:little, :big, nil] the endianness of +input+.
    # @param length [Integer, :eof, nil] vector length if loading an array.
    # @param offset [Integer, nil] byte offset to seek before loading.
    # @param limit [Integer, nil] maximum bytes readable from +input+.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [Symbol,Integer,Array<Symbol,Integer>]
    def self.load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
      decode_value(@type.load(input, endian: endian, length: length, offset: offset, limit: limit, parent: parent, index: index), length)
    end

    # Convert a field of class {Enum} by loading it from +input+ and
    # dumping it to +output+. Returns the loaded field.
    # @param input [IO, String] the stream or binary string to load the field from.
    # @param output [IO] the stream to dump the field to.
    # @param input_endian [:little, :big, nil] the endianness of +input+.
    # @param output_endian [:little, :big, nil] the endianness of +output+.
    # @param length [Integer, :eof, nil] vector length if converting an array.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [Symbol,Integer,Array<Symbol,Integer>]
    def self.convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
      decode_value(@type.convert(input, output, input_endian: input_endian, output_endian: output_endian, length: length, parent: parent, index: index), length)
    end

    # Dump a field of class {Enum} to +output+.
    # @param value [Symbol, Integer, Array<Symbol, Integer>] value(s) to dump.
    # @param output [IO] the stream to dump the field to.
    # @param endian [:little, :big, nil] the endianness of +output+.
    # @param length [Integer, :eof, nil] vector length if dumping an array.
    # @param parent [Structure, nil] ignored.
    # @param index [Integer, nil] ignored.
    # @return [nil]
    def self.dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
      v =
        if length == :eof
          value.collect { |elem| @map_from.fetch(elem, elem) }
        elsif length
          length.times.collect { |i| elem = value[i]; @map_from.fetch(elem, elem) }
        else
          @map_from.fetch(value, value)
        end
      @type.dump(v, output, endian: endian, length: length, parent: parent, index: index)
    end
  end

  class Structure
    # Create a new field of a type inheriting from {LibBin::Enum} and name +name+.
    # See {field} for more options.
    # @param name [Symbol,String] name of the field.
    # @param type [Symbol,Class] underlying integer type (e.g. +:uint16+ or +LibBin::UInt16+).
    # @param map [Hash{Symbol => Integer}] enum values.
    # @return self
    def self.enum(name, type, map, **opts)
      klass = Class.new(LibBin::Enum) do |c|
        c.type = type
        c.map = map
      end
      self.field(name, klass, **opts)
    end
  end
end
