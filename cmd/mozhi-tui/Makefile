.PHONY: build clean test run

BINARY = mozhi-tui

build:
	go build -ldflags="-s -w" -o $(BINARY) ./cmd/

clean:
	rm -f $(BINARY)

test:
	go test ./...

run: build
	./$(BINARY) version
