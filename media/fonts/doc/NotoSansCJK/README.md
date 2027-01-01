# Noto Sans CJK

Chinese, Japanese and Korean letters, regular and bold. From Google and Adobe, <https://github.com/notofonts/noto-cjk>, Sans version 2.004, SIL Open Font License 1.1 (LICENSE.txt).

The two files here are the upstream collections with four of their ten faces: Japanese, Korean, Simplified and Traditional Chinese. `make.py` makes them; the letters are unchanged.
Left out are Hong Kong and the monospaced faces, because every face costs start-up time and memory.

Programs that ask for a Windows font of these languages (SimSun, Microsoft YaHei, MS Gothic, Meiryo, Malgun Gothic, MingLiU and so on) get the matching face:
`FontSubstitutes` in `boot/bootdata/hivesft.inf`. Letters that our own fonts lack come from here too: `FontLink\SystemLink` in the same file.
