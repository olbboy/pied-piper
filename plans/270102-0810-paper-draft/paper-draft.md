# Byte-exact recompression of Office documents and PNG images, measured against paq8px

**Draft 2, 2 January 2027. Not submitted anywhere.** [Author and affiliation to be filled in.]
All `drea` figures are for commit `2e0a546`.

## Abstract

Word, Excel and PowerPoint files are zip archives, so their contents are already compressed, and general-purpose compressors gain little on them. We describe `drea`, a compressor that undoes the inner compression, models what it finds, and restores the original file byte for byte. On 274 Office files from two independent sources its output is 13.2% smaller in total than that of paq8px v218 preceded by precomp, the strongest rival we measured, and smaller on 237 of the files. It takes about one eightieth of the CPU time (median over files). On two sets of PNG images it is 13.1% and 26.8% smaller.

We also report where this does not hold. `drea` is larger than paq8px on GIF (by 6.0%) and on most JPEG images. Much of its advantage on small files comes from a built-in dictionary: without it, `drea` is still 8.8% smaller in total, but smaller on only 96 of the 274 files. When paq8px is given the same dictionary, `drea` is 9.9% smaller in total and smaller on 145 files. An ablation shows that modelling spreadsheet cells by row and column is worth 16–22% on Excel files.

## 1. Introduction

A `.docx` file is a zip archive of XML parts and images. The XML is compressed with deflate, the images with deflate (PNG), LZW (GIF) or Huffman codes (JPEG). A compressor that sees only the outer bytes sees something close to noise. To do better it must undo those layers, and to be usable for archiving it must put back exactly the same bytes, although many different deflate streams decode to the same content.

This idea is not new. precomp [12], preflate [1, 2], Grittibanzli [3] and paq8px [6] all do it in some form. This paper is a system description and a measurement. Its contributions are:

1. **A spreadsheet model** that reads the row and column of each cell from the XML and predicts from the cell above and from counting sequences. We found no earlier compressor that does this inside Excel's XML.
2. **Reconstruction of optimally parsed deflate streams** (7-Zip, Zopfli, high levels of libdeflate) by recomputing the shortest path through a block under that block's own code table. We found no earlier tool that does this.
3. **A measurement** on 274 Office, 142 PNG, 100 GIF and 204 JPEG files, including comparisons that take away our own advantage, an ablation, and the cases where we lose.

"We found no" refers to a search of papers, patents and public repositories on 2 January 2027. We have not searched the encode.su forum, where much work of this kind is discussed.

## 2. Related work

**Undoing deflate.** preflate-rs estimates the parameters of the original encoder, reruns its search and stores corrections [2]. Grittibanzli also predicts the encoder's choices [3]. PZA (December 2026) rebuilds the output of several encoders, including Zopfli for streams up to 64 KiB, and handles others, 7-Zip among them, with a predictor and corrections [4]. We measure it in Section 5.1.

**Context mixing.** paq8px mixes the predictions of many models, with specialised ones for XML, images and, in recent versions, text tables. Its table model already predicts from the field above and from numeric trends, for text divided into lines and fields [5]. Our spreadsheet model applies the same kind of prediction to cells found through XML tags.

**Dictionaries.** Brotli has a built-in dictionary (RFC 7932) and zstd accepts external ones (RFC 8878). Ours differs only in being chosen per Office format and read by a context-mixing model.

**GIF.** paq8px and PAIA [9] undo LZW and model the pixels. PAIA's author reports better results than paq8px v217 on another set of images; on ours it is the other way round (Section 5.1).

**Colour tables and JPEG.** Predicting a colour table from neighbouring nodes is known [7, 8], as is byte-exact JPEG recompression [10]. We claim neither.

## 3. Method

**Taking a file apart.** `drea` finds deflate, PNG, GIF and JPEG data anywhere in a block, up to six layers deep. It produces a plan for reassembly, a text holding all ordinary and unpacked bytes, and a stream of corrections. Checksums and the zip directory are recomputed, not stored.

**Deflate by rerunning the search.** For streams written by zlib, both sides rerun zlib's match search, and only departures from it are coded.

**Deflate by shortest path.** Optimal parsers choose the cheapest sequence of literals and matches under an estimate of the cost of each symbol. The code table a block carries is a close stand-in for that estimate. We therefore code the table first, and both sides then compute the cheapest path through the content under it. Where several paths cost the same, encoders differ by habit: one of seven tie-breaking rules is chosen and recorded. What still differs is coded as corrections. The original encoder need not be identified.

**XML and spreadsheets.** The byte model knows the open element, the attribute, and what was written last time in the same place. In worksheets it also knows the cell above in the same column, and the number that would come next if a row number, cell address or string index keeps counting.

**Dictionary.** The model reads 18–30 KB of text typical of the format before it starts. The text comes from templates in open-source libraries and the vocabulary of ECMA-376.

**Pixels.** Pixels of PNG and GIF images are coded by a mix of contexts and extrapolations, with PNG's row filters undone first.

**Determinism.** All model arithmetic is on integers, so that archives decode identically across compilers and processors. Lepton set itself the same requirement [10].

## 4. Experimental setup

**Files.** Office: 84 files from the Apache POI test suite, held out during development, and 230 files from NapierOne [11], a public research data set. PNG: 87 held-out images and 55 from other packages. GIF: 100 images from NapierOne.

**Rival.** precomp v0.4.7 followed by paq8px v218 at level 8. precomp was run both with and without opening PNG, and the smaller result kept for each file. We also ran PZA 0.4.0 at its highest level (`--best`) on all Office files, and PAIA 0.2.0 on all GIF images.

**Selection.** paq8px is slow, so on NapierOne it was run only on files that unpack to at most 2 MB, plus five large workbooks. Those five are near copies of each other; we count one, leaving 190 files. Two Word files were stopped after 40 minutes in paq8px and are not counted. On GIF, paq8px was run on the first 15 images.

**Losslessness.** Every file compressed by `drea` was decompressed and compared byte for byte, without a failure. The same was done for PZA and PAIA. The output of paq8px was not decompressed in the Office comparison.

**Machine.** Apple M5 Pro, one thread per file, several files at once. Times are CPU times. PZA has no build for macOS and ran in a Linux virtual machine on the same computer.

## 5. Results

### 5.1 Size

| Set | Files | paq8px | `drea` | Difference | `drea` smaller on |
|---|---:|---:|---:|---:|---:|
| Word, POI | 30 | 1,552,026 | 1,333,954 | −14.1% | 27 |
| Excel, POI | 28 | 547,920 | 505,185 | −7.8% | 19 |
| PowerPoint, POI | 26 | 4,769,726 | 4,088,465 | −14.3% | 24 |
| Word, NapierOne | 87 | 3,443,577 | 3,184,530 | −7.5% | 77 |
| Excel, NapierOne | 74 | 1,377,667 | 841,463 | −38.9% | 67 |
| PowerPoint, NapierOne | 29 | 4,390,344 | 3,997,308 | −9.0% | 23 |
| PNG, held out | 87 | 3,198,010 | 2,778,715 | −13.1% | 63 |
| PNG, other | 55 | 2,217,625 | 1,622,734 | −26.8% | 44 |
| GIF, NapierOne | 15 | 5,334,906 | 5,652,367 | **+6.0%** | 0 |

The newer tools are further behind:

| Rival | Set | Files | Difference | `drea` smaller on |
|---|---|---:|---:|---:|
| PZA `--best` | Office, POI | 84 | −26.5% | 84 |
| PZA `--best` | Office, NapierOne | 226 | −24.9% | 224 |
| PAIA | GIF, NapierOne | 100 | −4.9% | 100 |

On the 15 GIF images measured with all three, paq8px is smallest (5,334,906 bytes), then `drea` (5,652,367), then PAIA (5,931,855). PAIA is about four times faster than `drea`.

The two sources disagree strongly about Excel. Neither figure should be quoted alone.

### 5.2 Taking away our advantage

`drea` carries a dictionary and paq8px does not. We removed the difference in both directions.

**Neither has it.**

| Set | Files | Difference | `drea` smaller on |
|---|---:|---:|---:|
| POI | 84 | −10.6% | 27 |
| of which Excel | 28 | **+2.5%** | 7 |
| NapierOne | 190 | −7.5% | 69 |
| of which Word | 87 | −0.1% | 25 |
| Both sets | 274 | −8.8% | 96 |

**Both have it.** The same dictionary was placed in front of the input of paq8px, and the compressed size of the dictionary alone subtracted.

| Set | Files | Difference | `drea` smaller on |
|---|---:|---:|---:|
| POI | 84 | −11.4% | 43 |
| of which Excel | 28 | **+0.7%** | 8 |
| NapierOne | 190 | −8.8% | 102 |
| of which Word | 87 | −1.5% | 39 |
| Both sets | 274 | −9.9% | 145 |

With equal knowledge, then, `drea` is smaller in total and on about half of the files. The size of the file matters more than its format:

| Original size | Files | As shipped | Smaller on | Neither has the dictionary | Smaller on | Both have it | Smaller on |
|---|---:|---:|---:|---:|---:|---:|---:|
| under 20 KB | 55 | −38.3% | 55 | +3.8% | 14 | −5.8% | 40 |
| 20–100 KB | 147 | −17.7% | 134 | +1.7% | 40 | −1.9% | 63 |
| over 100 KB | 72 | −12.1% | 48 | −10.6% | 42 | −11.0% | 42 |

On small files most of the advantage is the dictionary. On large files it is in how images and tables are opened and modelled. We do not claim that `drea`'s model of text is better than that of paq8px: below 100 KB the two are close with the dictionary, and `drea` is behind without it.

### 5.3 What each part contributes

Increase in total size when one part is switched off. Every variant restored every file. Each pair is POI / NapierOne.

| Part switched off | Word | Excel | PowerPoint |
|---|---:|---:|---:|
| Dictionary | 6.1 / 1.5% | 11.1 / 3.9% | 1.8 / 2.0% |
| XML model, cells included | 1.4 / 0.8% | 25.5 / 34.4% | 0.7 / 1.1% |
| Cells only | 1.2 / 0.6% | 16.2 / 22.0% | 0.4 / 0.6% |
| PNG | 10.1 / 6.8% | 8.8 / 0.1% | 8.1 / 11.7% |
| JPEG | 12.3 / 8.1% | 10.4 / 0.3% | 30.9 / 23.6% |
| Shortest path | 0.0 / 0.0% | 0.0 / 0.0% | 0.0 / 0.0% |

"Cells only" also switches off a small related change, which we did not separate. On 100 GIF images, not opening LZW costs 72.7%.

**The shortest path does nothing for Office files**, which are rarely written by optimal parsers. It matters for PNG: without it the held-out set grows by 5.4% and the other set by 1.9%. On the 29 and 8 images it touches, growth is 11.5% and 20.6%. We first ran the PNG test after seeing the Office result.

### 5.4 Speed

| Compression, CPU time | paq8px | `drea` |
|---|---:|---:|
| 84 POI files | 30,841 s | 137 s |
| 190 NapierOne Office files | 29,844 s | 231 s |
| 15 GIF images | 384 s | 39 s |

On Office files `drea` is about 80 times faster (median per file; range 14 to 3,029). On GIF it is about 10 times faster. Other programs were running during part of the `drea` measurement, so its times are if anything too high. Decompression takes `drea` as long as compression, roughly 0.1 MB/s of unpacked data. That is far slower than zip, and suits files that are kept for long and read rarely.

### 5.5 Where `drea` loses

- **GIF:** larger than paq8px on all 15 images.
- **JPEG:** compared with the best rival, 3.3% larger on 132 images taken from Office files (smaller on 10), 1.7% larger on 54 images from Scratch (smaller on 3), and 4.7% smaller on 18 from endless-sky (smaller on 9).
- **Single Office files:** the worst is `0061-docx.docx`, at 205,576 bytes against 165,247 for paq8px with the dictionary.

## 6. Limitations

- One author and one machine; nobody outside has repeated the measurements.
- The NapierOne comparison leans towards small and medium files, because of the time paq8px needs.
- preflate-rs, Grittibanzli and cmix were not measured. The value of the shortest path is shown only against `drea` without it.
- The dictionary and the POI files both come from open-source projects. The files were held out, but overlap in style is possible. NapierOne is the more independent test.
- JPEG weighs heavily in PowerPoint files, so those figures will move with any change to the JPEG model.

## 7. Conclusion

For Office documents and PNG images, a compressor can be smaller than paq8px and, on Office files, about eighty times faster, while restoring every byte. Most of this comes from knowing the format: what an Office file always contains, where a cell stands in its column, and how a stream was written. It does not come from a stronger general model.

## Availability

Source code: https://github.com/olbboy/drea, under PolyForm Noncommercial 1.0.0, which is not an open-source licence. Test files are not redistributed. Figures per file are in `plans/reports/`.

## References

1. D. Steinke. preflate. https://github.com/deus-libri/preflate
2. Microsoft. preflate-rs. https://github.com/microsoft/preflate-rs
3. Google. Grittibanzli, 2018. https://github.com/google/grittibanzli
4. PZA: packZIP Algorithm, 2026. https://github.com/YadeWira/PZA
5. paq8px, TableModel. https://github.com/hxim/paq8px/blob/master/src/model/TableModel.cpp
6. paq8px. https://github.com/hxim/paq8px
7. Lossless compression of color look-up table via hierarchical differential encoding or cellular interpolative prediction. US8294953, 2012.
8. A. Balaji S.R., G. Sharma, M. Q. Shaw, R. Guay. Hierarchical Compression of Color Look Up Tables. CIC 15, 2007.
9. PAIA: packAnimatedImage Algorithm, 2026. https://github.com/YadeWira/PAIA
10. D. R. Horn, K. Elkabany, C. Lesniewski-Lass, K. Winstein. The Design, Implementation, and Deployment of a System to Transparently Compress Hundreds of Petabytes of Image Files for a File-Storage Service. NSDI 2017.
11. NapierOne data set, Edinburgh Napier University. https://doi.org/10.48550/arXiv.2201.08154
12. C. Schneider. Precomp. https://github.com/schnaader/precomp-cpp

To read before citing: XMill (SIGMOD 2000), XMLPPM (DCC 2001), SCMPPM (DCC 2004), XWRT (2007).
