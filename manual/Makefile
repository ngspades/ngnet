# The manual: Typst sources -> HTML (site/) and PDF. `make help` lists the targets.
CHAPTERS := $(shell sed -n 's/.*file: "\([^"]*\)".*/\1/p' chapters.typ)
TYPST := typst compile --features html --root .

.PHONY: all site pdf publish clean help

all: site pdf

help:
	@echo "site      HTML of every chapter and the landing page in site/"
	@echo "pdf       a PDF a chapter in site/pdf/ and site/ngnet-manual.pdf"
	@echo "publish   push site/ to the gh-pages branch"
	@echo "clean     remove site/"

site:
	python3 tools/build_site.py

pdf:
	mkdir -p site/pdf
	@for c in $(CHAPTERS); do $(TYPST) --input chapter=$$c entry.typ site/pdf/$$c.pdf 2>/dev/null || exit 1; echo pdf $$c; done
	$(TYPST) book.typ site/ngnet-manual.pdf 2>/dev/null

publish: site pdf
	sh tools/publish.sh

clean:
	rm -rf site
