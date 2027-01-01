Video decoders from [smear](https://github.com/alecharmon/smear), MIT licensed, at commit
`00cf6d6bd44d9c11a4b2a7a18e6e2f4f526fbc20`.

Only the libraries `h264`, `vp9` and what they need (`mp4`, `mkv`, `subs`) are here. Their command line tools, fuzzers and tests are left
out, because Blood refuses packages from outside that bring programs with access to the system. The `package.blood` files were changed to
fit; the sources were not.
