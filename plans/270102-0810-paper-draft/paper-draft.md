# Byte-exact recompression of Office documents, measured against paq8px

**Draft 3, 2 January 2027. Technical report for arXiv, not submitted anywhere.** [Author and affiliation to be filled in.]
All `drea` figures are for commit `2e0a546`.

## Abstract

Word, Excel and PowerPoint files are zip archives, so their contents are already compressed, and general-purpose compressors gain little on them. We describe `drea`, a compressor that undoes the inner compression, models what it finds, and restores the original file byte for byte. On 274 Office files from two independent sources its output is 13.2% smaller in total than that of paq8px v218 preceded by precomp, the strongest rival we measured, and smaller on 237 of the files. It takes about one eightieth of the CPU time (median over files).

We also report where this does not hold. Much of the advantage comes from a built-in dictionary of typical Office text. When paq8px is given the same dictionary, `drea` is 9.9% smaller in total but smaller on only 145 of the 274 files; when neither has it, `drea` is 8.8% smaller in total but smaller on only 96. One file in which paq8px misses a large JPEG image accounts for part of the total: without it, 13.2% becomes 11.5%. `drea` is larger than paq8px on GIF and on most JPEG images. An ablation shows that modelling spreadsheet cells by row and column saves space on all 128 Excel files: switching it off enlarges them by 16–22% in total, and the median file by 2.8% in one source and 15.7% in the other. The files were not all unseen during development, and we say which results that affects.

## 1. Introduction

A `.docx` file is a zip archive of XML parts and images. The XML is compressed with deflate, the images with deflate (PNG), LZW (GIF) or Huffman codes (JPEG). A compressor that sees only the outer bytes sees something close to noise. To do better it must undo those layers, and to be usable for archiving it must put back exactly the same bytes, although many different deflate streams decode to the same content.

This idea is not new. precomp [12], preflate [1, 2], Grittibanzli [3] and paq8px [6] all do it in some form. This paper is a system description and a measurement. Its contributions are:

1. **A spreadsheet model** that reads the row and column of each cell from the XML and predicts from the cell above and from counting sequences. We found no earlier compressor that does this inside Excel's XML.
2. **A way to reconstruct optimally parsed deflate streams** (7-Zip, Zopfli, high levels of libdeflate) without identifying the encoder: recompute the shortest path through a block under that block's own code table. Rebuilding such streams is not new in itself; PZA does it for some encoders by running them again [4]. We found no earlier tool that takes the costs from the block. This part does nothing for Office files (Section 5.3).
3. **A measurement** on 274 Office, 142 PNG, 100 GIF and 204 JPEG files, including comparisons that take away our own advantages, an ablation, and the cases where we lose.

"We found no" refers to a search of papers, patents and public repositories on 2 January 2027. We have not searched the encode.su forum, where much work of this kind is discussed, nor examined how the cmix family treats tables. An earlier example may exist in either place.

## 2. Related work

**Undoing deflate.** preflate-rs estimates the parameters of the original encoder, reruns its search and stores corrections [2]. Grittibanzli also predicts the encoder's choices [3]. PZA (December 2026) rebuilds the output of several encoders, including Zopfli for streams up to 64 KiB, and handles others, 7-Zip among them, with a predictor and corrections [4]. We measure it in Section 5.1.

**Context mixing.** paq8px mixes the predictions of many models, with specialised ones for XML, images and, in recent versions, text tables. Its table model already predicts from the field above and from numeric trends, for text divided into lines and fields [5]. Our spreadsheet model applies the same kind of prediction to cells found through XML tags.

**XML and columns.** Compressing a table column by column is old, and so is applying the idea to XML. XMill groups values into containers by the path of tags that leads to them, which its authors describe as a generalisation of column-wise compression in databases, and it offers a delta compressor for integers [13]. That separates columns when each has its own tag. In an Excel worksheet every cell has the same tag and the column is written inside an attribute (`r="B7"`), so grouping by path puts all columns together. XMLPPM keeps separate models for element names, structure, attributes and text, and tells each the enclosing tag [14]. SCMPPM keeps one text model per element, and XWRT replaces frequent words by references to a dictionary; we know these two only from a survey [15]. None of these descriptions mentions reading a column from a cell address. Our contribution is therefore a narrow one: known kinds of prediction, applied to cells located by their address, without reordering the file.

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

**Files.** Office: 84 files from the Apache POI test suite, set aside during development, and 230 files from NapierOne [11], a public research data set. PNG: 87 images set aside during development and 55 from other packages. GIF: 100 images from NapierOne.

**How unseen the files were.** No parameter was tuned on the test files, but results on them did steer the work, so this is not a blind test.

- *POI.* A first comparison on these 84 files showed that `drea` lost on Excel and could not open GIF. We then worked on both, using 188 other POI files, and measured the 84 again.
- *NapierOne.* These files were downloaded after that work was finished. The first measurement on them is the only blind one: `drea` was 9.3% smaller in total than paq8px on the 190 files, and smaller on 157.
- *JPEG.* That measurement showed that `drea` lost on JPEG. We then changed the JPEG model. Parameters were set on 96 other images, but six intermediate versions were tried on the 204 JPEG test images, 132 of which come from the NapierOne Office files. The last version before this change was 11.2% smaller than paq8px on the 274 files, and smaller on 225. The difference from the 13.2% reported below should be read with that in mind.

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
| PNG, set aside | 87 | 3,198,010 | 2,778,715 | −13.1% | 63 |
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

**One file carries much of the POI result.** In `KEY02.pptx` paq8px does not recognise a JPEG image of 1.5 MB, either directly or after precomp, and produces 1,371,132 bytes against 929,290. That is a real limitation of the rival, but it is one file. Without it the difference on PowerPoint from POI falls from −14.3% to −7.0%, on all of POI from −13.7% to −9.1%, and on the 274 files from −13.2% to −11.5%.

**PNG: the advantage is in opening the files, not in modelling pixels.** Most of our PNG images had been through an optimiser, and paq8px opened only 38 of the 142 by itself. precomp opens them all, but paq8px then no longer knows that it is looking at an image. We therefore repacked every image with plain zlib, which paq8px does open, and compared again:

| `drea` against paq8px | PNG, set aside | PNG, other |
|---|---:|---:|
| Real files, existing tools (table above) | −13.1% | −26.8% |
| Images opened for paq8px, cost of restoring the file added | **+4.6%** | −10.8% |
| Images opened for paq8px, cost of restoring ignored | **+16.5%** | +0.4% |

The cost of restoring is the size of precomp's reconstruction data for the same images (271,897 and 203,673 bytes). No existing tool combines the two in this way, so the second row describes a rival that could be built, not one that exists. It shows that paq8px predicts pixels better than `drea` does, and that a better front end for paq8px would overtake `drea` on the first set.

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

With equal knowledge, then, `drea` is smaller in total and on about half of the files. Totals are dominated by large files, so we also give the median file, with 95% intervals from 10,000 bootstrap resamples of the 274 files:

| Comparison | Difference in total | Median file | `drea` smaller on | Two largest gains, share of net gain |
|---|---:|---:|---:|---:|
| As shipped | −13.2% (−18.5 to −8.4) | −23.8% (−26.7 to −20.5) | 237 | 33% |
| Neither has the dictionary | −8.8% (−14.3 to −3.7) | **+3.8%** (+2.6 to +5.2) | 96 | 50% |
| Both have it | −9.9% (−15.5 to −4.7) | −1.7% (−3.8 to +1.0) | 145 | 46% |

As shipped, `drea` wins by either measure. With equal knowledge the picture is mixed. When both have the dictionary, the number of wins does not differ from chance (sign test, p = 0.36), although wins tend to be larger than losses (Wilcoxon signed-rank test on log ratios, p = 0.005). When neither has it, the typical file is larger with `drea`, and the smaller total comes from a minority of files. The tests and the resampling treat files as independent, which files from one source are not entirely. They were added after the results were known.

The size of the file matters more than its format:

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

"Cells only" also switches off a small related change, which we did not separate. Without the two, every one of the 128 Excel files grows, but unevenly: the median file grows by 2.8% (POI) and 15.7% (NapierOne), and 90% of the saving comes from 7 of the 28 and 26 of the 100 files. The NapierOne column of this table includes the five large workbooks that are near copies; counting one of them leaves the total at 22.0%. On 100 GIF images, not opening LZW costs 72.7%.

**The shortest path does nothing for Office files**, which are rarely written by optimal parsers. It matters for PNG: without it the set put aside grows by 5.4% and the other set by 1.9%. On the 29 and 8 images it touches, growth is 11.5% and 20.6%. We first ran the PNG test after seeing the Office result.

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
- **PNG, if the images are opened for paq8px:** 4.6% larger on the set put aside (Section 5.1).
- **Single Office files:** the worst is `0061-docx.docx`, at 205,576 bytes against 165,247 for paq8px with the dictionary.

## 6. Limitations

- One author and one machine; nobody outside has repeated the measurements.
- The test files were not all unseen (Section 4). A new set of files, measured once with the code frozen, would be the proper test.
- The NapierOne comparison leans towards small and medium files, because of the time paq8px needs. It covers 190 of the 230 files but only 27% of their bytes.
- preflate-rs, Grittibanzli and cmix were not measured. The value of the shortest path is shown only against `drea` without it.
- The dictionary and the POI files both come from open-source projects. The test files were kept out of the dictionary, but overlap in style is possible. NapierOne is the more independent test.
- JPEG weighs heavily in PowerPoint files, so those figures will move with any change to the JPEG model.

## 7. Conclusion

For Office documents, a compressor can be smaller in total than paq8px and about eighty times faster, while restoring every byte. Most of this comes from knowing the format: what an Office file always contains, where a cell stands in its column, and how a stream was written. It does not come from a stronger general model: given the same dictionary, paq8px is smaller on almost half of the files, and given opened images it is better on pixels.

## Availability

Source code: https://github.com/olbboy/drea, under PolyForm Noncommercial 1.0.0, which is not an open-source licence. Test files are not redistributed. Compressed sizes per file are in `plans/reports/`. The scripts that ran the rivals and built the ablation variants, and the times of paq8px per file, are not yet in the repository, so the speed figures cannot be recomputed from it.

## Use of AI tools

This work made heavy use of a generative AI system, Claude (Anthropic), through Claude Code. Claude wrote most of the code of `drea` described here, ran the measurements, searched the literature and drafted this text, working from the author's instructions and decisions. Of the 186 commits up to `2e0a546`, 83 name Claude as their author; this understates its part, because later commits made with it carry the author's name. A separate Claude session was asked to criticise an earlier draft, and several of the corrections here follow from it. That is not an independent review by a person. An AI system cannot be an author; the author takes full responsibility for the contents. [Author: confirm this paragraph, and that you have checked the text, before submitting.]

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
13. H. Liefke, D. Suciu. XMill: an Efficient Compressor for XML Data. SIGMOD 2000, pp. 153–164. https://doi.org/10.1145/342009.335405
14. J. Cheney. Compressing XML with Multiplexed Hierarchical PPM Models. DCC 2001, p. 163. https://doi.org/10.1109/dcc.2001.917147
15. S. Sakr. An Experimental Investigation of XML Compression Tools, 2008. https://arxiv.org/abs/0806.0075
