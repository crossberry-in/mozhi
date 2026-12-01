package main

import (
 "bytes"
 "crypto/sha256"
 "encoding/hex"
 "encoding/json"
 "errors"
 "io"
 "regexp"
)
var digestPattern = regexp.MustCompile(`^[a-f0-9]{64}$`)

// Reject duplicate JSON keys: last-key-wins is unsuitable for security metadata.
func decodeJSON(data []byte, out any) error {
	if len(data) > maxMetadata {
		return errors.New("metadata too large")
	}
	d := json.NewDecoder(bytes.NewReader(data))
	var value func(int) error
	value = func(depth int) error {
		if depth > 64 {
			return errors.New("metadata nesting limit")
		}
		t, e := d.Token()
		if e != nil {
			return e
		}
		if delim, ok := t.(json.Delim); ok {
			switch delim {
			case '{':
				keys := map[string]bool{}
				for d.More() {
					k, e := d.Token()
					if e != nil {
						return e
					}
					s, ok := k.(string)
					if !ok || keys[s] {
						return errors.New("duplicate or invalid JSON key")
					}
					keys[s] = true
					if e = value(depth + 1); e != nil {
						return e
					}
				}
			case '[':
				for d.More() {
					if e := value(depth + 1); e != nil {
						return e
					}
				}
			default:
				return errors.New("invalid JSON delimiter")
			}
			_, e = d.Token()
			return e
		}
		return nil
	}
	if e := value(0); e != nil {
		return errors.New("invalid JSON metadata")
	}
	if _, e := d.Token(); e != io.EOF {
		return errors.New("trailing JSON metadata")
	}
	if e := json.Unmarshal(data, out); e != nil {
		return errors.New("invalid metadata fields")
	}
	return nil
}

func sum(data []byte) string { d := sha256.Sum256(data); return hex.EncodeToString(d[:]) }

