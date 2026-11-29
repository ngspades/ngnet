# The manual: Typst sources -> HTML (site/) and PDF. The chapters are made from
# ../README.md and ../docs by tools/gen_docs.py. `make help` lists the targets.
CHAPTERS := $(shell sed -n 's/.*file: "\([^"]*\)".*/\1/p' chapters.typ)
TYPST := typst compile --features html --root .

.PHONY: all gen site pdf publish clean help

all: site pdf

help:
	@echo "gen       make chapters/ from ../README.md and ../docs"
	@echo "site      HTML of every chapter and the landing page in site/"
	@echo "pdf       a PDF a chapter in site/pdf/ and site/ngnet-manual.pdf"
	@echo "publish   push site/ to the gh-pages branch"
	@echo "clean     remove site/ and chapters/"

gen:
	python3 tools/gen_docs.py

site: gen
	python3 tools/build_site.py

pdf: gen
	mkdir -p site/pdf
	@for c in $(CHAPTERS); do $(TYPST) --input chapter=$$c entry.typ site/pdf/$$c.pdf 2>/dev/null || exit 1; echo pdf $$c; done
	$(TYPST) book.typ site/ngnet-manual.pdf 2>/dev/null

publish: site pdf
	sh tools/publish.sh

clean:
	rm -rf site chapters
