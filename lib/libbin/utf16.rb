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
        def size(value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
          return 2 * validate_length(length) if length

          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          value.encode(Encoding::UTF_16LE).bytesize + 2
        end

        # Return shape of a UTF-16 string field.
        def shape(value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
          previous_offset ||= 0
          kind ||= DataShape
          if length
            total = 2 * validate_length(length)
            return nil if total == 0
            return kind.new(previous_offset, previous_offset - 1 + total)
          end

          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)
          bytes = value.encode(Encoding::UTF_16LE).bytesize + 2
          kind.new(previous_offset, previous_offset - 1 + bytes)
        end

        # Load a UTF-16 string from +input+ and return a UTF-8 +String+.
        def load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
          ibig = resolve_big(endian)
          raw, _terminated = read_raw(input, ibig, parent, length, offset: offset, limit: limit)
          decode_raw(raw, ibig, !length.nil?)
        end

        # Encode +value+ as UTF-16 and write it to +output+.
        def dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
          raise TypeError, "no implicit conversion of #{value.class} into String" unless value.is_a?(String)

          obig = resolve_big(endian)
          encoded = value.encode(encoding_for(obig)).b
          endian_sym = obig ? :big : :little
          if length == :eof
            Str.dump(encoded, output, endian: endian_sym, length: encoded.bytesize, parent: parent, index: index)
          elsif length
            Str.dump(encoded, output, endian: endian_sym, length: 2 * validate_length(length), parent: parent, index: index)
          else
            Str.dump(encoded + "\x00\x00".b, output, endian: endian_sym, parent: parent, index: index)
          end
          nil
        end

        # Convert a UTF-16 string between endiannesses while copying from +input+ to +output+.
        def convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
          ibig = resolve_big(input_endian)
          obig = fixed_big.nil? ? (output_endian.nil? ? !ibig : (LibBin.resolve_endian(output_endian) == :big)) : fixed_big
          raw, terminated = read_raw(input, ibig, parent, length)
          out_bytes = ibig == obig ? raw : swap_utf16_bytes(raw)
          endian_sym = obig ? :big : :little
          if length == :eof || length
            Str.dump(out_bytes, output, endian: endian_sym, length: out_bytes.bytesize, parent: parent, index: index)
          else
            out_bytes = out_bytes + "\x00\x00".b if terminated
            Str.dump(out_bytes, output, endian: endian_sym, parent: parent, index: index)
          end
          decode_raw(raw, ibig, !length.nil?)
        end

        private

        def validate_length(length)
          len = Integer(length)
          raise ArgumentError, "length must be non-negative: #{len}" if len < 0
          len
        end

        def resolve_big(endian)
          return fixed_big unless fixed_big.nil?
          LibBin.resolve_endian(endian) == :big
        end

        def encoding_for(big)
          big ? Encoding::UTF_16BE : Encoding::UTF_16LE
        end

        def read_raw(input, _big, parent, length, offset: nil, limit: nil)
          if length == :eof
            return [Str.load(input, length: :eof, offset: offset, limit: limit, parent: parent), false]
          elsif length
            len = validate_length(length)
            if len == 0
              Str.load(input, length: 0, offset: offset, limit: limit, parent: parent) if offset || limit
              return ["".b, false]
            end
            return [Str.load(input, length: 2 * len, offset: offset, limit: limit, parent: parent), false]
          end

          if input.is_a?(String) && parent.nil?
            start = offset ? Integer(offset) : 0
            raise ArgumentError, "offset must be non-negative: #{start}" if start < 0
            total = input.bytesize
            raise LibBin::EOFError, "offset #{start} past end of string (#{total} bytes)" if offset && start > total
            avail = total - start
            lim = limit ? Integer(limit) : nil
            raise ArgumentError, "limit must be non-negative: #{lim}" if lim && lim < 0
            max_bytes = lim ? [lim, avail].min : avail
            raise ::EOFError, "end of file reached" if max_bytes == 0

            pos = start
            end_pos = start + max_bytes
            buf = "".b
            terminated = false
            while pos < end_pos
              if end_pos - pos < 2
                raise LibBin::EOFError, "could not read enough data: got 1 needed 2"
              end
              b0 = input.getbyte(pos)
              b1 = input.getbyte(pos + 1)
              pos += 2
              if b0 == 0 && b1 == 0
                terminated = true
                break
              end
              buf << b0 << b1
            end
            return [buf, terminated]
          end

          rem = limit ? Integer(limit) : nil
          raise ArgumentError, "limit must be non-negative: #{rem}" if rem && rem < 0
          first = true
          buf = "".b
          terminated = false
          loop do
            begin
              chunk = Str.load(input, length: 2, offset: first ? offset : nil, limit: rem, parent: parent)
            rescue LibBin::EOFError => e
              if e.message.start_with?("could not read enough data: got 0")
                raise ::EOFError, "end of file reached" if buf.empty?
                break
              end
              raise
            end
            first = false
            rem -= 2 if rem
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

    %w[UTF16 UTF16Raw UTF16_LE UTF16_LERaw UTF16_BE UTF16_BERaw].each do |cname|
      LibBin.const_set(cname, const_get(cname)) unless LibBin.const_defined?(cname, false)
    end

  end
end
