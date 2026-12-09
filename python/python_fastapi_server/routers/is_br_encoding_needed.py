"""
Content-types are brotli compressed, unless they are binary or already compressed, like images and NetCDF
"""

# Binary or already compressed content-types, compression makes them hardly smaller. Used as the exclude_content_types list of
# Starlette's IdentityResponder, for brotli and gzip, and by requires_encoding for the redis cache. "type/*" is any subtype of
# type, "" is a response without a content type.
DO_NOT_COMPRESS_CONTENT_TYPES = (
    "application/netcdf",
    "application/x-netcdf",
    "application/octet-stream",
    "application/zip",
    "application/gzip",
    "application/x-gzip",
    "application/pdf",
    "image/*",
    "video/*",
    "audio/*",
    "font/*",
    "",
)
CONTENT_TYPE_HEADER_LOWER = "content-type"


def requires_encoding(headers):
    """
    Content-types are brotli compressed, unless they are in DO_NOT_COMPRESS_CONTENT_TYPES, matched like Starlette's
    IdentityResponder does.
    """
    for k, value in headers.items():
        if k.lower() == CONTENT_TYPE_HEADER_LOWER:
            # Ignore parameters like charset and compare case insensitive
            media_type = value.split(";")[0].strip().lower()
            main_type = media_type.partition("/")[0]
            return media_type not in DO_NOT_COMPRESS_CONTENT_TYPES and f"{main_type}/*" not in DO_NOT_COMPRESS_CONTENT_TYPES
    return False
