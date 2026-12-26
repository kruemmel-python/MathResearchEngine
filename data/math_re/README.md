# Canonical Math_re Formula Corpus

`research.sqlite` is the canonical, read-only formula corpus used by AXIOMA.
It is versioned through Git LFS because it is too large for ordinary Git.

| Field | Value |
| --- | --- |
| File | `research.sqlite` |
| Size | 1,495,109,632 bytes |
| SHA-256 | `0B4735B4963AFF2CEFF14B37459F87B1AFEDDF8D1A89CCB3888C79A54FA93AE8` |

After cloning, retrieve the corpus with:

```powershell
git lfs pull
```

AXIOMA opens this database read-only. Discovery results, run artifacts and
candidate databases must be written to a separate project-local output folder.
