
typedef struct rtms_paging {
	struct rtms_paging	*next;
	struct rtms_paging	**paging_list_p;	/* back pointer to paging list pointer */
	int			callref;
	char			ident[7];
	int			tries;
	struct osmo_timer_list	timer;			/* timeout for paging */
} rtms_paging_t;

rtms_paging_t *create_paging(rtms_paging_t **paging_list_p, int callref, const char *ident);
void destroy_paging(rtms_paging_t *paging);
rtms_paging_t *get_paging_by_callref(rtms_paging_t **paging_list_p, int callref);
rtms_paging_t *get_paging_by_ident(rtms_paging_t **paging_list_p, const char *ident);
rtms_paging_t *get_paging(rtms_paging_t **paging_list_p);
const char *get_paging_ident(rtms_paging_t *paging);
void paging_refresh(void);
void rtms_trigger_paging(rtms_paging_t **paging_list_p);

