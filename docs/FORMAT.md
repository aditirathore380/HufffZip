# `.hz` archive format (version 1)

All integers are **little-endian**.

```
Archive  := Header Entry*
Header   := "HUFZ"(4)  version(u8 = 1)  entryCount(u32)

Entry    := nameLen(u16)  name(nameLen bytes, UTF-8, '/' separated)
            method(u8)         0 = stored, 1 = huffman
            originalSize(u64)
            crc32(u32)         CRC-32 of the ORIGINAL bytes
            payloadSize(u64)   bytes of data that follow
            [ codeTable ]      only if method == 1
            payload(payloadSize bytes)
```

## Code table (method 1)

Only the **code length** of each of the 256 byte values is stored; the actual
codes are rebuilt with the *canonical Huffman* rule, so no tree is saved.

Run-length encoding of the 256 lengths:

| byte read | meaning |
|-----------|---------|
| `L` (1..64) | the next symbol has code length `L` |
| `0`, then `N` (1..255) | the next `N` symbols are unused (length 0) |

Parsing stops once 256 symbols have been described. A typical English text
file needs ~60 bytes for its table instead of 256 (or 1+ KB for a stored tree).

### Canonical code assignment

1. Sort used symbols by `(length, symbol value)`.
2. First symbol gets code `0`.
3. For each next symbol: `code = (code + 1) << (len - previousLen)`.

## Payload

* **Stored**: raw bytes.
* **Huffman**: codes written MSB-first, packed into bytes, last byte zero-padded.
  The decoder stops after `originalSize` symbols, so the padding is harmless.

## Safety checks performed when reading

* magic + version, truncated header / payload detection
* entry names rejected if empty, absolute, contain `..`, `\`, `:` or `//` (zip-slip protection)
* code lengths must be <= 64 and satisfy the Kraft inequality
* `originalSize / 8 <= payloadSize` for Huffman entries (blocks decompression bombs)
* CRC-32 verified for every extracted file; partial output deleted on failure
