# NanoSVG model geometry dependency

These two zlib-licensed NanoSVG single headers are from the
repository's pinned SDL_image source revision. They are vendored separately
because native model discovery computes SVG alpha boundaries even in a
build which has no SDL or SDL_image source, headers, or libraries. The
copy of nanosvgrast.h drops SDL’s calling-convention macro on the qsort comparator; the rasterization algorithm is unchanged. Original copyright and license notices remain in both headers.
