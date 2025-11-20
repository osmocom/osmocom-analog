static inline char *my_strlcpy(char *restrict dst, const char *restrict src, size_t sz)
{
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wstringop-truncation"
	strncpy(dst, src, sz - 1);
#pragma GCC diagnostic pop
	dst[sz - 1] = '\0';
	return dst;
}

static inline char *my_strlcat(char *restrict dst, const char *restrict src, size_t sz)
{
	size_t dl = strlen(dst);
	if (dl < sz - 1)
		my_strlcpy(dst + dl, src, sz - dl);
	return dst;
}
