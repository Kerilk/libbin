require "libbin_c"

require_relative 'libbin/data_types'

# Container module, handles the global state default endianness and error output.
module LibBin

  @big = [0x12345678].pack("i") == "\x12\x34\x56\x78"
  @output = $stderr

  class << self
    attr_accessor :big
    attr_accessor :output
  end

  # Returns true the default endianness is big
  def self.default_big?
    @big
  end

  class Structure

    # @!parse
    #   attr_accessor :__parent
    #   attr_accessor :__index
    #   attr_accessor :__position
    #   attr_accessor :__cur_position
    #   attr_accessor :__input
    #   attr_accessor :__output
    #   attr_accessor :__input_big
    #   attr_accessor :__output_big
    #
    #   attr_accessor :__offset
    #   attr_accessor :__condition
    #   attr_accessor :__type
    #   attr_accessor :__length
    #   attr_accessor :__count
    #   attr_accessor :__iterator
    #   attr_accessor :__value
    #
    #   # @method __dump_fields
    #   # Dump fields according to the internal state of +self+
    #   # @return [Structure] self

    # @!visibility private
    def inspect
      to_s
    end

    # @!visibility private
    def self.inherited(subclass)
      subclass.instance_variable_set(:@fields, @fields ? @fields.dup : [])
      subclass.instance_variable_set(:@stride, defined?(@stride) ? @stride : nil)
      subclass.instance_variable_set(:@promoted_accessors, defined?(@promoted_accessors) && @promoted_accessors ? @promoted_accessors.dup : [])
    end

    # @!visibility private
    def self.include(*mods)
      res = super
      __bump_override_gen
      res
    end

    # @!visibility private
    def self.prepend(*mods)
      res = super
      __bump_override_gen
      res
    end

    # @!visibility private
    def self.extend(*mods)
      res = super
      __bump_override_gen
      res
    end

    # Returns the size of the structure
    # @param offset [Integer] position in the stream
    # @param parent [Structure] if given, parent structure
    # @param index [Integer] index if part of a repeated field inside parent
    # @return [Integer] size of the structure
    def __size(offset = 0, parent = nil, index = nil)
      __shape(offset, parent, index, DataRange).size
    end

    # Returns the alignement of the structure
    # @return [Integer] alignment of the structure
    def self.align
      return @always_align if @always_align
      align = @fields.collect(&:align).select { |v| v }.max
      align = 0 unless align
      align
    end

    # Set the structure as needing to always be aligned
    # @param align [true, Integer] if true use the fields' maximum alignment
    # @return align
    def self.set_always_align(align)
      if align == true
        @always_align = @fields.collect(&:align).select { |v| v }.max || 0
      else
        if align && (!align.kind_of?(Integer) || align <= 0 || (align - 1) & align != 0)
          raise "alignment must be a power of 2"
        end
        @always_align = align
      end
      align
    end

    STRIDE_UNSET = Object.new.freeze
    private_constant :STRIDE_UNSET

    # Set or get the minimum fixed stride (byte size) for the structure.
    # @param val [Integer, String, Proc, nil] fixed byte stride or expression
    # @return [Integer, Proc, nil]
    def self.stride(val = STRIDE_UNSET)
      return (defined?(@stride) ? @stride : nil) if val.equal?(STRIDE_UNSET)
      self.stride = val
      self
    end

    # Set the fixed stride (byte size) for the structure.
    # @param val [Integer, String, Proc, nil] fixed byte stride or expression
    # @return [Integer, Proc, nil]
    def self.stride=(val)
      case val
      when nil
        @stride = nil
      when Integer
        raise ArgumentError, "stride must be positive: #{val}" if val <= 0
        @stride = val
      when String
        @stride = __preprocess_expression(val)
      when Proc
        @stride = val
      else
        raise TypeError, "stride must be an Integer, String, Proc, or nil"
      end
      Structure.__bump_override_gen
      val
    end

    class << self
      alias always_align= set_always_align
      attr_reader :always_align
      attr_reader :fields
    end

    # Returns the size of a structure
    # @param value [Structure,Array<Structure>] field or array of field to get the size of
    # @param offset [Integer] position in the stream
    # @param parent [Structure] if given, parent structure
    # @param index [Integer] index if part of a repeated field inside parent
    # @param length [Integer] if given, the length of the vector
    def self.size(value, offset = 0, parent = nil, index = nil, length = nil)
      if length
        shape(value, offset, parent, index, DataRange, length).size
      else
        value.__shape(offset, parent, index, DataRange).size
      end
    end

    # Return the structure class fields
    # @return [Array<Field>]
    def __fields
      return self.class.fields
    end

  end

end
