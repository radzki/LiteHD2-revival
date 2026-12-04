/* Copy to config.h for a private test build with a provider compiled in.
 * Public builds use -DXT_RELEASE and do not need this file. Never commit config.h. */
#define XT_SERVER   "provider.example.com:8080"
#define XT_USER     "user"
#define XT_PASS     "password"
#define XT_LIVE_EXT "m3u8"   /* or "ts" */
