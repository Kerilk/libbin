# frozen_string_literal: true

require 'bigdecimal'

module LibBin
  class Structure

    # Shared helpers for extended floating-point scalar types (Borland48, Float80, Float128).
    module ExtendedFloatSupport
      # @private
      module ClassMethods
        def size(_value = nil, previous_offset: 0, length: nil, parent: nil, index: nil)
          length ? byte_size * Integer(length) : byte_size
        end

        def shape(_value = nil, previous_offset: 0, kind: DataShape, length: nil, parent: nil, index: nil)
          previous_offset ||= 0
          kind ||= DataShape
          total = length ? byte_size * Integer(length) : byte_size
          return nil if total == 0
          kind.new(previous_offset, previous_offset + total - 1)
        end

        def load(input, endian: nil, length: nil, offset: nil, limit: nil, parent: nil, index: nil)
          big = endian_override.nil? ? (LibBin.resolve_endian(endian) == :big) : endian_override
          sz = byte_size
          if length == :eof
            raw = Str.load(input, endian: endian, length: :eof, offset: offset, limit: limit, parent: parent, index: index)
            cnt = raw.bytesize / sz
            Array.new(cnt) { |i| decode_bytes(raw.byteslice(i * sz, sz), big) }
          elsif length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            if len == 0
              Str.load(input, endian: endian, length: 0, offset: offset, limit: limit, parent: parent, index: index) if offset || limit
              return []
            end
            raw = Str.load(input, endian: endian, length: sz * len, offset: offset, limit: limit, parent: parent, index: index)
            Array.new(len) { |i| decode_bytes(raw.byteslice(i * sz, sz), big) }
          else
            decode_bytes(Str.load(input, endian: endian, length: sz, offset: offset, limit: limit, parent: parent, index: index), big)
          end
        end

        def dump(value, output, endian: nil, length: nil, parent: nil, index: nil)
          big = endian_override.nil? ? (LibBin.resolve_endian(endian) == :big) : endian_override
          endian_sym = big ? :big : :little
          if length == :eof
            buf = +""
            buf.force_encoding(Encoding::BINARY)
            value.each { |elem| buf << encode_bytes(elem, big) }
            Str.dump(buf, output, endian: endian_sym, length: buf.bytesize, parent: parent, index: index)
          elsif length
            len = Integer(length)
            raise ArgumentError, "length must be non-negative: #{len}" if len < 0
            raise ArgumentError, "array too short for length: got #{value.length} needed #{len}" if value.length < len
            buf = +""
            buf.force_encoding(Encoding::BINARY)
            len.times { |i| buf << encode_bytes(value[i], big) }
            Str.dump(buf, output, endian: endian_sym, length: byte_size * len, parent: parent, index: index)
          else
            Str.dump(encode_bytes(value, big), output, endian: endian_sym, length: byte_size, parent: parent, index: index)
          end
          nil
        end

        def convert(input, output, input_endian: nil, output_endian: nil, length: nil, parent: nil, index: nil)
          ibig = endian_override.nil? ? (LibBin.resolve_endian(input_endian) == :big) : endian_override
          obig = endian_override.nil? ? (output_endian.nil? ? !ibig : (LibBin.resolve_endian(output_endian) == :big)) : endian_override
          val = load(input, endian: ibig ? :big : :little, length: length, parent: parent, index: index)
          dump(val, output, endian: obig ? :big : :little, length: length, parent: parent, index: index)
          val
        end
      end

      def self.included(base)
        base.extend(ClassMethods)
      end

      def self.binary_to_bigdecimal(sign, sig, shift, dec_prec)
        if shift >= 0
          val = BigDecimal(sig << shift)
        else
          val = BigDecimal(Rational(sig, 1 << (-shift)), dec_prec)
        end
        sign == 1 ? -val : val
      end

      def self.numeric_to_rational(value)
        case value
        when Float
          value.abs.to_r
        when BigDecimal
          value.abs.to_r
        else
          Rational(value.abs)
        end
      end

      def self.negative_value?(value)
        case value
        when BigDecimal
          value.sign < 0
        when Float
          value < 0.0 || (value == 0.0 && (1.0 / value).infinite? == -1)
        else
          value < 0
        end
      end

      # Compute round-to-nearest-even (biased_exp, significand) for non-zero finite value.
      # Returns [:inf, nil] on overflow, or [biased_exp, sig] otherwise.
      def self.quantize_ieee(r, sig_bits, bias, max_biased)
        num = r.numerator
        den = r.denominator
        k = num.bit_length - den.bit_length
        if (k >= 0 ? num < (den << k) : (num << (-k)) < den)
          k -= 1
        elsif (k >= 0 ? num >= (den << (k + 1)) : (num << (-k - 1)) >= den)
          k += 1
        end

        biased = k + bias
        if biased >= 1
          shift = (sig_bits - 1) - k
          if shift >= 0
            q_num = num << shift
            q_den = den
          else
            q_num = num
            q_den = den << (-shift)
          end
          mant, rem = q_num.divmod(q_den)
          cmp = (rem << 1) <=> q_den
          mant += 1 if cmp > 0 || (cmp == 0 && mant.odd?)
          if mant >= (1 << sig_bits)
            mant >>= 1
            biased += 1
          end
          return [:inf, 0] if biased >= max_biased
          [biased, mant]
        else
          shift = bias + sig_bits - 2
          q_num = num << shift
          mant, rem = q_num.divmod(den)
          cmp = (rem << 1) <=> den
          mant += 1 if cmp > 0 || (cmp == 0 && mant.odd?)
          if mant >= (1 << (sig_bits - 1))
            [1, mant]
          else
            [0, mant]
          end
        end
      end
    end
    private_constant :ExtendedFloatSupport

    # Turbo Pascal / Borland 48-bit (6-byte) real floating point type (decoded as {Float}).
    class Borland48
      include ExtendedFloatSupport

      class << self
        def byte_size; 6; end
        def align; 2; end
        def always_align; false; end
        def endian_override; nil; end

        def decode_bytes(raw, big)
          raw = raw.reverse if big
          b0, b1, b2, b3, b4, b5 = raw.unpack("C6")
          return 0.0 if b0 == 0
          m_lo = b1 | (b2 << 8) | (b3 << 16) | (b4 << 24)
          m_hi = b5 & 0x7F
          sign = (b5 >> 7) & 1
          sig = (1 << 39) | (m_hi << 32) | m_lo
          val = Math.ldexp(sig.to_f, b0 - 168)
          sign == 1 ? -val : val
        end

        def encode_bytes(value, big)
          f = value.to_f
          raise RangeError, "Borland48 cannot represent non-finite value #{value.inspect}" unless f.finite?
          if f == 0.0
            bytes = ("\x00" * 6).b
            return big ? bytes.reverse : bytes
          end
          sign = (f < 0.0) ? 1 : 0
          mant, exp2 = Math.frexp(f.abs)
          biased = exp2 + 128
          sig = Math.ldexp(mant, 40).round
          if sig >= (1 << 40)
            sig >>= 1
            biased += 1
          end
          if biased <= 0
            bytes = ("\x00" * 6).b
            return big ? bytes.reverse : bytes
          end
          raise RangeError, "Borland48 overflow for #{value.inspect}" if biased > 255
          frac = sig & 0x7F_FFFF_FFFF
          b5 = ((frac >> 32) & 0x7F) | (sign << 7)
          bytes = [biased, frac & 0xFF, (frac >> 8) & 0xFF, (frac >> 16) & 0xFF, (frac >> 24) & 0xFF, b5].pack("C6")
          big ? bytes.reverse : bytes
        end
      end
    end

    # Little-endian 48-bit Borland real.
    class Borland48_LE < Borland48
      def self.endian_override; false; end
    end

    # Big-endian 48-bit Borland real.
    class Borland48_BE < Borland48
      def self.endian_override; true; end
    end

    # IEEE 754 x87 80-bit extended precision floating point type (decoded as {BigDecimal}).
    class Float80
      include ExtendedFloatSupport

      DEC_PREC = 25
      private_constant :DEC_PREC

      class << self
        def byte_size; 10; end
        def align; 2; end
        def always_align; false; end
        def endian_override; nil; end

        def decode_bytes(raw, big)
          if big
            se, sig = raw.unpack("S>Q>")
          else
            sig, se = raw.unpack("Q<S<")
          end
          sign = (se >> 15) & 1
          exp = se & 0x7FFF

          if exp == 0x7FFF
            return BigDecimal("NaN") if (sig & 0x7FFF_FFFF_FFFF_FFFF) != 0
            return sign == 1 ? BigDecimal("-Infinity") : BigDecimal("Infinity")
          end
          if exp == 0
            return (sign == 1 ? BigDecimal("-0") : BigDecimal("0")) if sig == 0
            return ExtendedFloatSupport.binary_to_bigdecimal(sign, sig, -16445, DEC_PREC)
          end

          ExtendedFloatSupport.binary_to_bigdecimal(sign, sig, exp - 16383 - 63, DEC_PREC)
        end

        def encode_bytes(value, big)
          if value.respond_to?(:nan?) && value.nan?
            se = 0x7FFF
            sig = 0xC000_0000_0000_0000
          elsif value.respond_to?(:infinite?) && (inf = value.infinite?)
            sign = inf < 0 ? 1 : 0
            se = (sign << 15) | 0x7FFF
            sig = 0x8000_0000_0000_0000
          elsif value == 0
            sign = ExtendedFloatSupport.negative_value?(value) ? 1 : 0
            se = sign << 15
            sig = 0
          else
            sign = ExtendedFloatSupport.negative_value?(value) ? 1 : 0
            r = ExtendedFloatSupport.numeric_to_rational(value)
            biased, mant = ExtendedFloatSupport.quantize_ieee(r, 64, 16383, 0x7FFF)
            if biased == :inf
              se = (sign << 15) | 0x7FFF
              sig = 0x8000_0000_0000_0000
            else
              se = (sign << 15) | biased
              sig = mant
            end
          end
          big ? [se, sig].pack("S>Q>") : [sig, se].pack("Q<S<")
        end
      end
    end

    # Little-endian 80-bit IEEE extended precision float.
    class Float80_LE < Float80
      def self.endian_override; false; end
    end

    # Big-endian 80-bit IEEE extended precision float.
    class Float80_BE < Float80
      def self.endian_override; true; end
    end

    # IEEE 754 binary128 quadruple precision floating point type (decoded as {BigDecimal}).
    class Float128
      include ExtendedFloatSupport

      DEC_PREC = 40
      FRAC_MASK = (1 << 112) - 1
      private_constant :DEC_PREC, :FRAC_MASK

      class << self
        def byte_size; 16; end
        def align; 16; end
        def always_align; false; end
        def endian_override; nil; end

        def decode_bytes(raw, big)
          if big
            hi, lo = raw.unpack("Q>Q>")
          else
            lo, hi = raw.unpack("Q<Q<")
          end
          sign = (hi >> 63) & 1
          exp = (hi >> 48) & 0x7FFF
          frac = ((hi & 0xFFFF_FFFF_FFFF) << 64) | lo

          if exp == 0x7FFF
            return BigDecimal("NaN") if frac != 0
            return sign == 1 ? BigDecimal("-Infinity") : BigDecimal("Infinity")
          end
          if exp == 0
            return (sign == 1 ? BigDecimal("-0") : BigDecimal("0")) if frac == 0
            return ExtendedFloatSupport.binary_to_bigdecimal(sign, frac, -16494, DEC_PREC)
          end

          sig = (1 << 112) | frac
          ExtendedFloatSupport.binary_to_bigdecimal(sign, sig, exp - 16383 - 112, DEC_PREC)
        end

        def encode_bytes(value, big)
          if value.respond_to?(:nan?) && value.nan?
            hi = (0x7FFF << 48) | (1 << 47)
            lo = 0
          elsif value.respond_to?(:infinite?) && (inf = value.infinite?)
            sign = inf < 0 ? 1 : 0
            hi = (sign << 63) | (0x7FFF << 48)
            lo = 0
          elsif value == 0
            sign = ExtendedFloatSupport.negative_value?(value) ? 1 : 0
            hi = sign << 63
            lo = 0
          else
            sign = ExtendedFloatSupport.negative_value?(value) ? 1 : 0
            r = ExtendedFloatSupport.numeric_to_rational(value)
            biased, mant = ExtendedFloatSupport.quantize_ieee(r, 113, 16383, 0x7FFF)
            if biased == :inf
              hi = (sign << 63) | (0x7FFF << 48)
              lo = 0
            else
              frac = mant & FRAC_MASK
              hi = (sign << 63) | (biased << 48) | (frac >> 64)
              lo = frac & 0xFFFF_FFFF_FFFF_FFFF
            end
          end
          big ? [hi, lo].pack("Q>Q>") : [lo, hi].pack("Q<Q<")
        end
      end
    end

    # Little-endian 128-bit IEEE quadruple precision float.
    class Float128_LE < Float128
      def self.endian_override; false; end
    end

    # Big-endian 128-bit IEEE quadruple precision float.
    class Float128_BE < Float128
      def self.endian_override; true; end
    end

  end
end
