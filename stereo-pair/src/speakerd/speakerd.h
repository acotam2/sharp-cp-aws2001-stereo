/* speakerd - runs one speaker of the pair: network, web page and API, button, LED, sound programs. */
#ifndef SPEAKERD_H
#define SPEAKERD_H
#define _GNU_SOURCE
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>
#include <netinet/in.h>

#define BANDS 9
#define API_VERSION 1
#define PRESETS 10       /* all settings must fit in one message between the speakers, see peer.c */
#define PRESET_NAME 32   /* bytes */
enum { MODE_LOCAL, MODE_STANDALONE };
enum { ROLE_AUTO, ROLE_LEADER, ROLE_FOLLOWER };

/* ---- util.c */
extern char dir_prog[256], dir_run[256], dir_conf[256];
int64_t now_ms(void);
void logmsg(const char *f, ...) __attribute__((format(printf, 1, 2)));
void random_bytes(void *p, size_t n);
void more_entropy(void);
int rerun(const char *file);                                      /* runs the command line saved from /proc */
int pack(const char *dir);                                        /* writes a tar file to stdout */
int read_file(const char *path, char *buf, size_t size);          /* length or -1; always terminates */
int write_file(const char *path, const char *buf, size_t n);      /* plain write */
int save_file(const char *path, const char *buf, size_t n);       /* survives a power cut */
void to_hex(char *out, const void *in, size_t n);
int from_hex(void *out, const char *in, size_t max);              /* bytes or -1 */
int valid_utf8(const char *s);
int env_int(const char *name, int otherwise);
/* starts argv with extra environment; output goes to *out_fd if given, else to the log file */
pid_t spawn(char *const argv[], char *const env[], int *out_fd, const char *log, int own_group);

/* ---- crypto.c */
void sha1(const void *data, size_t n, uint8_t out[20]);
void wifi_key(const char *password, const void *ssid, size_t ssid_len, char hex[65]);
int seal(const char *key, const char *text, uint8_t *out, size_t max);              /* length or -1 */
int unseal(const char *key, const uint8_t *in, size_t n, char *text, size_t max);   /* length or -1 */

/* ---- json.c */
typedef struct json {
  enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } type;
  char *key, *str;
  double num;
  struct json *child, *next;
} json;
json *json_parse(const char *text);   /* NULL if it is not valid */
void json_free(json *j);
json *json_get(json *obj, const char *key);
typedef struct { char *p; size_t n, max; } sbuf;
void sb(sbuf *b, const char *f, ...) __attribute__((format(printf, 2, 3)));
void sb_str(sbuf *b, const char *s);  /* quoted and escaped; bad UTF-8 is replaced */

/* ---- settings.c */
typedef struct { char name[PRESET_NAME + 1]; int gain[BANDS]; } preset_t;
typedef struct {
  uint32_t rev;
  int mode, eq_on, gain[BANDS] /* 0.1 dB */, balance, swap, latency_ms, airplay_ms;
  char name[65];
  int presets_n; preset_t preset[PRESETS];                  /* equaliser settings saved by the user */
  uint8_t home_ssid[33]; int home_len; char home_key[65];   /* key "" = no home network, "open" = no password */
  char ap_name[33], ap_key[65]; int ap_default;
  char tag[33];                                              /* "4f2k" in sharpstereo-4f2k.local; "" = sharpstereo.local */
} settings_t;
extern settings_t S;
extern int role, peer_known;
int home_known(void);
void host_name(char out[64], int r);                      /* this pair's name on the network, without .local */
void settings_defaults(settings_t *s);
int preset_name_ok(const char *name);
int settings_text(const settings_t *s, char *buf, size_t max);
int settings_read(settings_t *s, const char *text);       /* 0 if it is complete and undamaged */
void settings_load(void);
void settings_changed(int soon);                          /* raises rev; saves now or after a pause */
void settings_store(const settings_t *s);                 /* copy from the leader */
void settings_poll(int flush);
void role_save(int r);
void peer_known_save(int v);

/* ---- net.c */
typedef struct { char ssid[133]; int signal, secure, usable, ghz5; } network_t; /* ssid is UTF-8 */
extern network_t networks[48];
extern int networks_n;
extern int64_t networks_at, net_up_at;
enum { NET_OFF, NET_BUSY, NET_HOME, NET_AP, NET_JOINED };
extern int net_state, net_fallback;     /* fallback: own network although home Wi-Fi is wanted */
extern int scan_busy;
extern char net_ip[16];
extern struct { int state /* 0 none 1 running 2 ok 3 failed */; char error[24]; uint8_t ssid[33]; int len; int64_t at; } wifi_job;
extern char home_error[24];
void net_init(void);
void net_poll(void);
void net_replan(int delay_ms);          /* mode or network settings changed */
int net_try(const uint8_t *ssid, int len, const char *key, int delay_ms);
void net_candidate(const uint8_t *ssid, int len, const char *key);    /* follower: also look there */
int net_scan(void);
int net_on_home(void);                  /* already on the home network in the settings */
void net_stop(void);
const char *net_interface(void);
int net_fd(void);
void net_readable(void);
int phones_on_ap(void);

/* ---- peer.c */
extern int peer_online, leader_reachable;
extern char peer_ip[16], peer_version[24], peer_id[13], my_id[13];
extern uint32_t peer_rev;
int peer_missing(void);                 /* leader: the second speaker had time to come and didn't */
void peer_open(void);
int peer_fd(void);
void peer_readable(void);
void peer_poll(void);
void peer_push(void);                   /* leader: send the settings to the follower now */
void peer_push_candidate(const uint8_t *ssid, int len, const char *key);
void peer_event(const char *kind);      /* follower: hand a button press to the leader */
void peer_identify(void);

/* ---- audio.c */
extern int playing, audio_error, audio_no_bt; /* playing: 0 nothing, 1 Bluetooth, 2 AirPlay */
void audio_init(void);
void audio_poll(void);
void audio_settings(void);              /* sound settings changed */
void audio_network(void);               /* the network changed */
void audio_name(void);
void audio_airplay_restart(void);
void audio_stop(void);
int audio_preparing(void);              /* audio.sh is running */
int audio_fd(void);
void audio_readable(void);
void audio_reaped(pid_t pid, int status);

/* ---- led.c */
void led_init(void);
void led_poll(void);
void led_show(const char *signal, int ms);
int led_known(void);
int led_command(const char *signal);

/* ---- button.c */
void button_init(void);
int button_fd(void);
void button_readable(void);
void button_poll(void);

/* ---- mdns.c */
void mdns_network(void);
int mdns_fd(void);
void mdns_readable(void);
void mdns_poll(void);

/* ---- http.c */
int http_open(void);
struct pollfd;
int http_fds(struct pollfd *p, int max);
void http_ready(struct pollfd *p, int n);
void http_poll(void);

/* ---- main.c: things the API and the button both do */
extern const char *version;
extern int phone_stuck;                 /* the phone was asked to go and didn't */
int do_mode(int mode);                  /* 0, or -1 if home Wi-Fi is not known */
void do_pairing(void);
void do_reset(void);
void do_restart(int delay_ms);
void leader_event(const char *kind);
#endif
