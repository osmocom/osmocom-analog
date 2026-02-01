#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include "areas.h"

static struct rtms_areas {
	uint8_t		area;
	uint8_t		booking_in;
	const char	*name;
} rtms_areas[] = {
	{ 1,	11,	"Torino" },
	{ 2,	22,	"Milano" },
	{ 3,	31,	"Venezia" },
	{ 4,	41,	"Bologna" },
	{ 5,	33,	"Firenze" },
	{ 6,	12,	"Ancona" },
	{ 7,	21,	"Roma" },
	{ 8,	41,	"Napoli" },
	{ 9,	32,	"Catania" },
	{ 10,	13,	"Cagliari" },
	{ 0,	0,	NULL },
};

void area_list(void)
{
	int i;
	char name[33];

	printf("List of all areas:\n\n");
	printf(" Area # | Booking | Name         | Paging  | Interval\n");
	printf("        | -In     |              | Channel |\n");
	printf("--------|---------|--------------|---------|----------\n");

	for (i = 0; rtms_areas[i].name; i++) {
		memset(name, ' ', sizeof(name));
                memcpy(name, rtms_areas[i].name, strlen(rtms_areas[i].name));
                name[12] = '\0';
		printf(" %2d     | %d      | %s | %c       | %d\n",
		       rtms_areas[i].area,
		       rtms_areas[i].booking_in,
		       name,
		       rtms_areas[i].booking_in / 10 - 1 + 'A',
		       rtms_areas[i].booking_in % 10);
	}
}

uint8_t area_by_name(const char *name)
{
	int i;

	for (i = 0; rtms_areas[i].name; i++) {
		if (!strcasecmp(name, rtms_areas[i].name))
			return rtms_areas[i].area;
	}

	return 0;
}

int area_info(uint8_t area, uint8_t *booking_in_p, const char **name_p)
{
	int i;

	for (i = 0; rtms_areas[i].name; i++) {
		if (area == rtms_areas[i].area)
			break;
	}

	if (!rtms_areas[i].area)
		return -EINVAL;

	*name_p = rtms_areas[i].name;
	*booking_in_p = rtms_areas[i].booking_in;

	return 0;
}

uint8_t booking_in_by_name(const char *name)
{
	int i;

	for (i = 0; rtms_areas[i].name; i++) {
		if (!strcasecmp(name, rtms_areas[i].name))
			return rtms_areas[i].booking_in;
	}

	return 0;
}

int booking_in_info(uint8_t booking_in, uint8_t *area_p, const char **name_p)
{
	int i;

	for (i = 0; rtms_areas[i].name; i++) {
		if (booking_in == rtms_areas[i].booking_in)
			break;
	}

	if (!rtms_areas[i].booking_in)
		return -EINVAL;

	*name_p = rtms_areas[i].name;
	*area_p = rtms_areas[i].area;

	return 0;
}
