module LibBin
  class Structure

    # Base class for UTF-16 encoded strings (fixed code-unit length or NUL-terminated).
    class UTF16Base
      class << self
        # Optional fixed endianness override (+true+ BE, +false+ LE, or +nil+ to follow stream).
        def fixed_big
          nil
        end

        # Whether fixed-length reads strip trailing NUL padding.
        def trim?
          true
        end

        # Whether fields of this type auto-align by default.
        def always_align
          false
        end

        # Preferred alignment in bytes (2).
        def align
          2
        end

        # Return byte size of a fixed-length or NUL-terminated UTF-16 string.
        def size(value = nil, previous_offset = 0, parent = nil, index = nil, length = nil)
          return 2 * validate_length(length) if length

          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          value.encode(Encoding::UTF_16LE).bytesize + 2
        end

        # Return shape of a UTF-16 string field.
        def shape(value = nil, previous_offset = 0, parent = nil, index = nil, kind = DataShape, length = nil)
          previous_offset ||= 0
          kind ||= DataShape
          if length
            return kind.new(previous_offset, previous_offset - 1 + 2 * validate_length(length))
          end

          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          bytes = value.encode(Encoding::UTF_16LE).bytesize + 2
          kind.new(previous_offset, previous_offset - 1 + bytes)
        end

        # Load a UTF-16 string from +input+ and return a UTF-8 +String+.
        def load(input, input_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
          ibig = resolve_big(input_big)
          raw, _terminated = read_raw(input, ibig, parent, length)
          decode_raw(raw, ibig, !length.nil?)
        end

        # Encode +value+ as UTF-16 and write it to +output+.
        def dump(value, output, output_big = LibBin::default_big?, parent = nil, index = nil, length = nil)
          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)

          obig = resolve_big(output_big)
          encoded = value.encode(encoding_for(obig)).b
          if length
            Str.dump(encoded, output, obig, parent, nil, 2 * validate_length(length))
          else
            Str.dump(encoded + "\x00\x00".b, output, obig, parent)
          end
          nil
        end

        # Convert a UTF-16 string between endiannesses while copying from +input+ to +output+.
        def convert(input, output, input_big = LibBin::default_big?, output_big = !input_big, parent = nil, index = nil, length = nil)
          ibig = resolve_big(input_big)
          obig = fixed_big.nil? ? (output_big.nil? ? !ibig : !!output_big) : fixed_big
          raw, terminated = read_raw(input, ibig, parent, length)
          out_bytes = ibig == obig ? raw : swap_utf16_bytes(raw)
          if length
            Str.dump(out_bytes, output, obig, parent, nil, out_bytes.bytesize)
          else
            out_bytes = out_bytes + "\x00\x00".b if terminated
            Str.dump(out_bytes, output, obig, parent)
          end
          decode_raw(raw, ibig, !length.nil?)
        end

        private

        def validate_length(length)
          len = Integer(length)
          raise ArgumentError, "length must be non-negative: #{len}" if len < 0
          len
        end

        def resolve_big(flag)
          return fixed_big unless fixed_big.nil?
          flag.nil? ? LibBin::default_big? : !!flag
        end

        def encoding_for(big)
          big ? Encoding::UTF_16BE : Encoding::UTF_16LE
        end

        def read_raw(input, big, parent, length)
          if length
            len = validate_length(length)
            return ["".b, false] if len == 0
            return [Str.load(input, big, parent, nil, 2 * len), false]
          end

          buf = "".b
          terminated = false
          loop do
            begin
              chunk = Str.load(input, big, parent, nil, 2)
            rescue LibBin::EOFError => e
              if e.message.start_with?("could not read enough data: got 0")
                raise ::EOFError, "end of file reached" if buf.empty?
                break
              end
              raise
            end
            if chunk == "\x00\x00".b
              terminated = true
              break
            end
            buf << chunk
          end
          [buf, terminated]
        end

        def decode_raw(raw, big, fixed_len)
          slice = raw
          if fixed_len && trim?
            i = 0
            n = raw.bytesize
            while i + 1 < n
              if raw.getbyte(i) == 0 && raw.getbyte(i + 1) == 0
                slice = raw.byteslice(0, i)
                break
              end
              i += 2
            end
          end
          slice.dup.force_encoding(encoding_for(big)).encode(Encoding::UTF_8)
        end

        def swap_utf16_bytes(raw)
          raw.unpack("n*").pack("v*")
        end
      end
    end

    # Stream-endian NUL-trimmed UTF-16 string.
    class UTF16 < UTF16Base; end
    # Stream-endian untrimmed UTF-16 string.
    class UTF16Raw < UTF16Base; def self.trim?; false; end; end
    # Little-endian NUL-trimmed UTF-16 string.
    class UTF16_LE < UTF16Base; def self.fixed_big; false; end; end
    # Little-endian untrimmed UTF-16 string.
    class UTF16_LERaw < UTF16_LE; def self.trim?; false; end; end
    # Big-endian NUL-trimmed UTF-16 string.
    class UTF16_BE < UTF16Base; def self.fixed_big; true; end; end
    # Big-endian untrimmed UTF-16 string.
    class UTF16_BERaw < UTF16_BE; def self.trim?; false; end; end

    # Create a UTF-16 string field following stream endianness.
    # @return self
    def self.utf16(field_name, length = nil, trim: true, **opts)
      self.field(field_name, trim ? UTF16 : UTF16Raw, length: length, **opts)
    end

    # Create a little-endian UTF-16 string field.
    # @return self
    def self.utf16_le(field_name, length = nil, trim: true, **opts)
      self.field(field_name, trim ? UTF16_LE : UTF16_LERaw, length: length, **opts)
    end

    # Create a big-endian UTF-16 string field.
    # @return self
    def self.utf16_be(field_name, length = nil, trim: true, **opts)
      self.field(field_name, trim ? UTF16_BE : UTF16_BERaw, length: length, **opts)
    end

  end
end
