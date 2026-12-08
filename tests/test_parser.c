// Regression tests for the XML + EMU-2 parsers. Run with `make test`, which
// builds this file with AddressSanitizer and UndefinedBehaviorSanitizer.
//
// Usage: test_parser <path to sample_data/sample.txt>

#include <stdio.h>
#include <string.h>
#include "xml_parser.h"
#include "emu2_parser.h"
#include "murmur3.h"

// Number of metrics parsed from sample_data/sample.txt. If a change to the
// parser moves this, check whether it's a fix or a regression and update it.
// (Before the resync fix this was 18: the first corrupt byte halted parsing.
// Rejecting unparseable values took it from 2807 to 2797; restarting when a
// root of the same type reopens recovered one more.)
#define SAMPLE_EXPECTED_METRICS 2798

#define MAX_METRICS 8

static int failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
      fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
      failures++; \
    } \
  } while (0)

typedef struct {
  XmlParser xml;
  Emu2Parser emu2;
  Emu2Metric metrics[MAX_METRICS];
  long count;
  int emu2_errors;
} Harness;

static void on_tag(const char *tag, int is_terminating, void *userdata) {
  emu2_parser_process_tag(&((Harness *)userdata)->emu2, tag, is_terminating);
}

static void on_data(const char *data, void *userdata) {
  emu2_parser_process_data(&((Harness *)userdata)->emu2, data);
}

static void on_xml_error(void *userdata) {
  emu2_parser_reset(&((Harness *)userdata)->emu2);
}

static void on_emu2_error(void *userdata) {
  ((Harness *)userdata)->emu2_errors++;
}

static void on_metric(const Emu2Metric *metric, void *userdata) {
  Harness *h = (Harness *)userdata;

  if (h->count < MAX_METRICS) {
    h->metrics[h->count] = *metric;
  }
  h->count++;
}

// Forward XML events to a bare Emu2Parser (no Harness) for test_null_callbacks.
static void on_tag_null(const char *tag, int is_terminating, void *userdata) {
  emu2_parser_process_tag((Emu2Parser *)userdata, tag, is_terminating);
}

static void on_data_null(const char *data, void *userdata) {
  emu2_parser_process_data((Emu2Parser *)userdata, data);
}

static void feed_xml(XmlParser *xml, const char *input) {
  xml_parser_process(xml, input, strlen(input));
}

static void harness_init(Harness *h) {
  memset(h, 0, sizeof(*h));
  emu2_parser_init(&h->emu2, on_metric, on_emu2_error, h);
  xml_parser_init(&h->xml, on_tag, on_data, on_xml_error, h);
}

// Feeds input in small chunks, like a serial read loop would.
static void feed(Harness *h, const char *input) {
  size_t len = strlen(input);

  for (size_t off = 0; off < len; off += 7) {
    size_t n = len - off < 7 ? len - off : 7;
    xml_parser_process(&h->xml, input + off, n);
  }
}

// The fields each metric must have to be reported (see emu2_parser.c). Tests
// put them first; a field repeated later in the same metric overrides them.
#define DEMAND_FIELDS "<Demand>0x10</Demand><Multiplier>0x1</Multiplier><Divisor>0x1</Divisor>"
#define DEMAND_SCALE "<Multiplier>0x1</Multiplier><Divisor>0x1</Divisor>"
#define SUMMATION_FIELDS "<SummationDelivered>0x1</SummationDelivered><SummationReceived>0x0</SummationReceived>" \
  "<Multiplier>0x1</Multiplier><Divisor>0x1</Divisor>"
#define PRICE_FIELDS "<Price>0x1</Price><TrailingDigits>0x2</TrailingDigits>"
#define STATUS_FIELDS "<Status>Connected</Status><LinkStrength>0x64</LinkStrength>"

static const char *DEMAND = "<InstantaneousDemand>" DEMAND_FIELDS "</InstantaneousDemand>";

static int has_one_demand(Harness *h) {
  return h->count == 1 &&
    h->metrics[0].tag == EMU2_METRIC_InstantaneousDemand &&
    h->metrics[0].instantaneous_demand.demand == 0x10;
}

static void test_recovers_after_gt_in_data(void) {
  static Harness h;
  harness_init(&h);
  feed(&h, "<ConnectionStatus><Status>Con>nected</Status></ConnectionStatus>");
  feed(&h, DEMAND);
  CHECK(has_one_demand(&h));
}

static void test_recovers_after_unclosed_tag(void) {
  static Harness h;
  harness_init(&h);
  feed(&h, "<InstantaneousDemand><Dem<Demand>0x99</Demand></InstantaneousDemand>");
  feed(&h, DEMAND);
  CHECK(has_one_demand(&h));
}

static void test_recovers_after_overlong_tag(void) {
  static Harness h;
  static char input[6000];
  harness_init(&h);

  input[0] = '<';
  memset(input + 1, 'A', 5000);
  input[5001] = '>';
  input[5002] = '\0';

  feed(&h, input);
  feed(&h, DEMAND);
  CHECK(has_one_demand(&h));
}

static void test_crlf_inside_tag(void) {
  static Harness h;
  harness_init(&h);
  feed(&h, "<InstantaneousDemand>\r\n  <Demand>0x10</De\r\nmand>\r\n  " DEMAND_SCALE "\r\n</InstantaneousDemand>\r\n");
  CHECK(has_one_demand(&h));
}

static void test_rate_label_truncated(void) {
  static Harness h;
  static char input[512];
  char label[200];
  harness_init(&h);

  memset(label, 'L', 140);
  label[140] = '\0';
  snprintf(input, sizeof(input), "<PriceCluster>" PRICE_FIELDS "<RateLabel>%s</RateLabel></PriceCluster>", label);
  feed(&h, input);

  CHECK(h.count == 1);
  size_t cap = sizeof(h.metrics[0].price_cluster.rate_label);
  CHECK(strlen(h.metrics[0].price_cluster.rate_label) == cap - 1);
}

static void test_price_cluster_timestamp(void) {
  static Harness h;
  harness_init(&h);
  feed(&h,
    "<PriceCluster>" PRICE_FIELDS
    "<StartTime>0x11111111</StartTime>"
    "<TimeStamp>0x22222222</TimeStamp>"
    "</PriceCluster>");

  CHECK(h.count == 1);
  CHECK(h.metrics[0].price_cluster.start_time == 0x11111111);
  CHECK(h.metrics[0].price_cluster.timestamp == 0x22222222);
}

// A field that doesn't parse drops the whole metric (and reports an error)
// instead of reporting it with that field set to 0 or truncated.
static void expect_dropped(const char *input) {
  static Harness h;
  harness_init(&h);

  feed(&h, input);
  CHECK(h.count == 0);
  CHECK(h.emu2_errors == 1);

  // The next good metric still comes through.
  feed(&h, DEMAND);
  CHECK(has_one_demand(&h));
}

static void test_invalid_values_drop_metric(void) {
  // Not a number
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>0xZZ</Demand></InstantaneousDemand>");
  // Trailing junk
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>0x10junk</Demand></InstantaneousDemand>");
  // Sign, which strtoull() would accept
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>-1</Demand></InstantaneousDemand>");
  // Too big for the uint8_t field
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<DigitsRight>0x100</DigitsRight></InstantaneousDemand>");
  // Outside the signed 24-bit range in either encoding (see
  // test_demand_is_signed)
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>0x1000000</Demand></InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>0xFF7FFFFF</Demand></InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<Demand>0x100000000</Demand></InstantaneousDemand>");
  // Booleans must be exactly Y or N
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<SuppressLeadingZero>X</SuppressLeadingZero></InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand>" DEMAND_FIELDS "<SuppressLeadingZero>Yes</SuppressLeadingZero></InstantaneousDemand>");
  // Too big for 64 bits
  expect_dropped("<CurrentSummationDelivered>" SUMMATION_FIELDS "<SummationDelivered>0x10000000000000000</SummationDelivered></CurrentSummationDelivered>");
}

static void test_bool_values(void) {
  static Harness h;
  harness_init(&h);
  feed(&h,
    "<InstantaneousDemand>" DEMAND_FIELDS "<SuppressLeadingZero>Y</SuppressLeadingZero></InstantaneousDemand>"
    "<CurrentSummationDelivered>" SUMMATION_FIELDS "<SuppressLeadingZero>N</SuppressLeadingZero></CurrentSummationDelivered>");

  CHECK(h.count == 2);
  CHECK(h.metrics[0].instantaneous_demand.suppress_leading_zero == EMU2_BOOL_true);
  CHECK(h.metrics[1].current_summation_delivered.suppress_leading_zero == EMU2_BOOL_false);
}

static void test_max_values_accepted(void) {
  static Harness h;
  harness_init(&h);
  feed(&h,
    "<CurrentSummationDelivered>" SUMMATION_FIELDS
    "<DigitsRight>0xff</DigitsRight>"
    "<Divisor>0xffffffff</Divisor>"
    "<SummationDelivered>0xffffffffffffffff</SummationDelivered>"
    "</CurrentSummationDelivered>");

  CHECK(h.count == 1);
  CHECK(h.metrics[0].current_summation_delivered.digits_right == 0xff);
  CHECK(h.metrics[0].current_summation_delivered.divisor == 0xffffffff);
  CHECK(h.metrics[0].current_summation_delivered.summation_delivered == 0xffffffffffffffffULL);
}

// A metric missing a field its value depends on is dropped (and reported as
// an error) instead of being reported with that field as 0.
static void test_missing_fields_drop_metric(void) {
  expect_dropped("<InstantaneousDemand></InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand>" DEMAND_SCALE "</InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand><Demand>0x10</Demand><Multiplier>0x1</Multiplier></InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand><Demand>0x10</Demand><Divisor>0x1</Divisor></InstantaneousDemand>");
  // An empty element is missing too.
  expect_dropped("<InstantaneousDemand><Demand></Demand>" DEMAND_SCALE "</InstantaneousDemand>");
  expect_dropped("<InstantaneousDemand><Demand/>" DEMAND_SCALE "</InstantaneousDemand>");
  // A field from outside the metric's own list doesn't count.
  expect_dropped("<InstantaneousDemand><Price>0x10</Price>" DEMAND_SCALE "</InstantaneousDemand>");

  expect_dropped("<CurrentSummationDelivered><SummationDelivered>0x1</SummationDelivered>"
    "<Multiplier>0x1</Multiplier><Divisor>0x1</Divisor></CurrentSummationDelivered>");
  expect_dropped("<PriceCluster><Price>0x1</Price></PriceCluster>");
  expect_dropped("<ConnectionStatus><Status>Connected</Status></ConnectionStatus>");

  // Each metric type with exactly its required fields is reported.
  {
    static Harness h;
    harness_init(&h);
    feed(&h,
      "<InstantaneousDemand>" DEMAND_FIELDS "</InstantaneousDemand>"
      "<CurrentSummationDelivered>" SUMMATION_FIELDS "</CurrentSummationDelivered>"
      "<PriceCluster>" PRICE_FIELDS "</PriceCluster>"
      "<ConnectionStatus>" STATUS_FIELDS "</ConnectionStatus>");
    CHECK(h.count == 4);
    CHECK(h.emu2_errors == 0);
  }
}

static int32_t parse_demand(const char *value) {
  static Harness h;
  static char input[256];
  harness_init(&h);
  snprintf(input, sizeof(input), "<InstantaneousDemand>" DEMAND_SCALE "<Demand>%s</Demand></InstantaneousDemand>", value);
  feed(&h, input);

  CHECK(h.count == 1);
  return h.metrics[0].instantaneous_demand.demand;
}

// Demand is a signed 24-bit value, negative while exporting, sent as 24-bit
// or 32-bit two's complement.
static void test_demand_is_signed(void) {
  CHECK(parse_demand("0x000416") == 1046);
  CHECK(parse_demand("0x7FFFFF") == 8388607);

  // 24-bit
  CHECK(parse_demand("0x800000") == -8388608);
  CHECK(parse_demand("0xFFFE0C") == -500);
  CHECK(parse_demand("0xFFFFFF") == -1);

  // 32-bit
  CHECK(parse_demand("0xFF800000") == -8388608);
  CHECK(parse_demand("0xFFFFFE0C") == -500);
  CHECK(parse_demand("0xFFFFFFFF") == -1);
  CHECK(parse_demand("0xFFFFFFF0") == -16);  // aioraven's test value
}

// Channel is sent as plain decimal (Zigbee channels 11-26), not hex.
static void test_channel_is_decimal(void) {
  static Harness h;
  harness_init(&h);
  feed(&h, "<ConnectionStatus><Status>Connected</Status><Channel>13</Channel><LinkStrength>0x64</LinkStrength></ConnectionStatus>");

  CHECK(h.count == 1);
  CHECK(h.metrics[0].connection_status.channel == 13);
  CHECK(h.metrics[0].connection_status.link_strength == 100);

  // A hex-looking channel is malformed.
  expect_dropped("<ConnectionStatus>" STATUS_FIELDS "<Channel>0x0d</Channel></ConnectionStatus>");
}

// When a root is never terminated, nothing from it may leak into the next one.
static void test_unterminated_root_does_not_leak(void) {
  static Harness h;

  // Different root type. Besides the MAC ID, PriceCluster's price and
  // start_time share union offsets with InstantaneousDemand's multiplier and
  // divisor, so stale values would show up there.
  harness_init(&h);
  feed(&h,
    "<PriceCluster>"
    "<MeterMacId>0x1111</MeterMacId>"
    "<Price>0x2222</Price>"
    "<StartTime>0x3333</StartTime>"
    "<InstantaneousDemand>"
    "<Demand>0x10</Demand>"
    DEMAND_SCALE
    "</InstantaneousDemand>");

  CHECK(has_one_demand(&h));
  CHECK(h.metrics[0].meter_mac_id == 0);
  CHECK(h.metrics[0].instantaneous_demand.multiplier == 1);
  CHECK(h.metrics[0].instantaneous_demand.divisor == 1);
  CHECK(h.metrics[0].instantaneous_demand.timestamp == 0);

  // Same root type opening again: must start a fresh metric, not merge.
  harness_init(&h);
  feed(&h,
    "<InstantaneousDemand>"
    "<MeterMacId>0x1111</MeterMacId>"
    "<Multiplier>0x5</Multiplier>"
    "<InstantaneousDemand>"
    "<Demand>0x10</Demand>"
    DEMAND_SCALE
    "</InstantaneousDemand>");

  CHECK(has_one_demand(&h));
  CHECK(h.metrics[0].meter_mac_id == 0);
  CHECK(h.metrics[0].instantaneous_demand.multiplier == 1);
}

// The C hash must match the values gen.py computed with Python's mmh3, and
// must not depend on how the key is aligned in memory (Xtensa faults on
// unaligned 32-bit loads; UBSan reports them on any platform).
static void test_murmur3(void) {
  static const struct {
    const char *name;
    uint32_t id;
  } tags[] = {
    {"Demand", EMU2_TAG_Demand},                          // 6 bytes: 1 block + 2 tail
    {"Tier", EMU2_TAG_Tier},                              // 4 bytes: no tail
    {"Price", EMU2_TAG_Price},                            // 5 bytes: 1 tail
    {"Channel", EMU2_TAG_Channel},                        // 7 bytes: 3 tail
    {"CurrentSummationDelivered", EMU2_TAG_CurrentSummationDelivered},
  };
  char buffer[64 + 4];

  for (size_t i = 0; i < sizeof(tags) / sizeof(tags[0]); i++) {
    size_t len = strlen(tags[i].name);

    for (size_t offset = 0; offset < 4; offset++) {
      memcpy(buffer + offset, tags[i].name, len);
      CHECK(murmur3_32(buffer + offset, len, 42) == tags[i].id);
    }
  }
}

// Tags not in emu2_tags.txt are skipped, as long as they open and close
// properly.
static void test_unknown_tag_ignored(void) {
  static Harness h;
  harness_init(&h);
  feed(&h,
    "<InstantaneousDemand>"
    "<FWVersion>0x99</FWVersion>"
    DEMAND_FIELDS
    "</InstantaneousDemand>");

  CHECK(has_one_demand(&h));
}

// "abtxkalh" isn't a known tag, but its murmur3 hash (seed 42) equals the ID
// of DigitsRight (found by brute force). It must not be taken for DigitsRight.
static void test_hash_collision_ignored(void) {
  static Harness h;
  harness_init(&h);
  feed(&h,
    "<InstantaneousDemand>"
    "<DigitsRight>0x3</DigitsRight>"
    DEMAND_FIELDS
    "<abtxkalh>0x7</abtxkalh>"
    "</InstantaneousDemand>");

  CHECK(murmur3_32("abtxkalh", 8, 42) == EMU2_TAG_DigitsRight);
  CHECK(has_one_demand(&h));
  CHECK(h.metrics[0].instantaneous_demand.digits_right == 3);
}

// Records XML events as text: <tag> and </tag> for tags, [data] for data and
// ! for errors.
typedef struct {
  XmlParser xml;
  char log[256];
} XmlRecorder;

static void rec_append(XmlRecorder *r, const char *a, const char *b, const char *c) {
  size_t len = strlen(r->log);
  snprintf(r->log + len, sizeof(r->log) - len, "%s%s%s", a, b, c);
}

static void rec_tag(const char *tag, int is_terminating, void *userdata) {
  rec_append((XmlRecorder *)userdata, is_terminating ? "</" : "<", tag, ">");
}

static void rec_data(const char *data, void *userdata) {
  rec_append((XmlRecorder *)userdata, "[", data, "]");
}

static void rec_error(void *userdata) {
  rec_append((XmlRecorder *)userdata, "!", "", "");
}

// Feeds input one byte at a time and compares the recorded events.
static void expect_xml(const char *input, const char *expected) {
  static XmlRecorder r;

  memset(&r, 0, sizeof(r));
  xml_parser_init(&r.xml, rec_tag, rec_data, rec_error, &r);
  for (const char *p = input; *p != '\0'; p++) {
    xml_parser_process(&r.xml, p, 1);
  }

  if (strcmp(r.log, expected) != 0) {
    fprintf(stderr, "  input:    %s\n  expected: %s\n  got:      %s\n", input, expected, r.log);
  }
  CHECK(strcmp(r.log, expected) == 0);
}

static void test_slash_in_tags(void) {
  expect_xml("<a>1</a>", "<a>[1]</a>");
  expect_xml("<a/>", "<a></a>");
  expect_xml("<a/><b>2</b>", "<a></a><b>[2]</b>");

  // A '/' anywhere else is corruption, e.g. from bytes lost on the serial
  // line. It used to make the tag a closing tag.
  expect_xml("<a/b><c>", "!<c>");
  expect_xml("<Digi7810ab0ac9311/DigitsRight><c>", "!<c>");
  expect_xml("</a/><c>", "!<c>");
  expect_xml("<//a><c>", "!<c>");

  // Empty tag names.
  expect_xml("<><c>", "!<c>");
  expect_xml("</><c>", "!<c>");

  // An unknown self-closing tag inside a metric doesn't disturb it.
  {
    static Harness h;
    harness_init(&h);
    feed(&h, "<InstantaneousDemand><Foo/>" DEMAND_FIELDS "</InstantaneousDemand>");
    CHECK(has_one_demand(&h));
  }
}

static void test_whitespace(void) {
  // Spaces around data are dropped; spaces inside it are kept.
  expect_xml("<a> 1 </a>", "<a>[1]</a>");
  expect_xml("<a>Block 1  </a>", "<a>[Block 1]</a>");
  expect_xml("<a>   </a>", "<a></a>");

  // Spaces after the tag name are allowed.
  expect_xml("<a ></a >", "<a></a>");
  expect_xml("<a />", "<a></a>");

  // Spaces before or inside the name aren't, and neither are attributes.
  expect_xml("< a><c>", "!<c>");
  expect_xml("</ a><c>", "!<c>");
  expect_xml("<a b><c>", "!<c>");
  expect_xml("<a x=\"1\"><c>", "!<c>");
  expect_xml("< ><c>", "!<c>");

  // A trailing space in a value used to fail the number parse and drop the
  // metric.
  {
    static Harness h;
    harness_init(&h);
    feed(&h, "<InstantaneousDemand> <Demand> 0x10 </Demand > " DEMAND_SCALE " </InstantaneousDemand>");
    CHECK(has_one_demand(&h));
  }
}

// Every callback may be NULL; the parsers must still run through real data.
static void test_null_callbacks(const char *path) {
  static XmlParser xml;
  static Emu2Parser emu2;
  char buffer[64];
  size_t n;
  FILE *f = fopen(path, "rb");

  CHECK(f != NULL);
  if (f == NULL) {
    return;
  }

  emu2_parser_init(&emu2, NULL, NULL, NULL);
  xml_parser_init(&xml, on_tag_null, on_data_null, NULL, &emu2);
  while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) {
    xml_parser_process(&xml, buffer, n);
  }
  fclose(f);

  // And the XML parser on its own, with no callbacks at all.
  xml_parser_init(&xml, NULL, NULL, NULL, NULL);
  feed_xml(&xml, "<a>1</a><b>2>3</b><c<d>");
}

static Emu2ConnectionStatus_status parse_status(const char *value) {
  static Harness h;
  static char input[256];
  harness_init(&h);
  snprintf(input, sizeof(input), "<ConnectionStatus><Status>%s</Status><LinkStrength>0x64</LinkStrength></ConnectionStatus>", value);
  feed(&h, input);

  CHECK(h.count == 1);
  return h.metrics[0].connection_status.status;
}

// Status values from the RAVEn XML API Manual v1.27, matched exactly.
static void test_connection_status(void) {
  CHECK(parse_status("Initializing") == EMU2ConnectionStatus_Initializing);
  CHECK(parse_status("Network Discovery") == EMU2ConnectionStatus_NetworkDiscovery);
  CHECK(parse_status("Joining") == EMU2ConnectionStatus_Joining);
  CHECK(parse_status("Join: Fail") == EMU2ConnectionStatus_JoinFail);
  CHECK(parse_status("Join: Success") == EMU2ConnectionStatus_JoinSuccess);
  CHECK(parse_status("Authenticating") == EMU2ConnectionStatus_Authenticating);
  CHECK(parse_status("Authenticating: Success") == EMU2ConnectionStatus_AuthenticatingSuccess);
  CHECK(parse_status("Authenticating: Fail") == EMU2ConnectionStatus_AuthenticatingFail);
  CHECK(parse_status("Connected") == EMU2ConnectionStatus_Connected);
  CHECK(parse_status("Disconnected") == EMU2ConnectionStatus_Disconnected);
  CHECK(parse_status("Rejoining") == EMU2ConnectionStatus_Rejoining);

  // No more first-letter matching: these used to become Connected/Rejoining.
  CHECK(parse_status("Connecting") == EMU2ConnectionStatus_Unknown);
  CHECK(parse_status("Rejoin") == EMU2ConnectionStatus_Unknown);
  CHECK(parse_status("connected") == EMU2ConnectionStatus_Unknown);

  // The values that existed before keep their numbers.
  CHECK(EMU2ConnectionStatus_Rejoining == 0);
  CHECK(EMU2ConnectionStatus_Connected == 1);
  CHECK(EMU2ConnectionStatus_Unknown == 2);
}

static void test_sample_file(const char *path) {
  static Harness h;
  char buffer[64];
  size_t n;
  FILE *f = fopen(path, "rb");

  CHECK(f != NULL);
  if (f == NULL) {
    return;
  }

  harness_init(&h);
  while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) {
    xml_parser_process(&h.xml, buffer, n);
  }
  fclose(f);

  if (h.count != SAMPLE_EXPECTED_METRICS) {
    fprintf(stderr, "sample: got %ld metrics, expected %d\n", h.count, SAMPLE_EXPECTED_METRICS);
  }
  CHECK(h.count == SAMPLE_EXPECTED_METRICS);
}

int main(int argc, char **argv) {
  if (argc != 2) {
    fprintf(stderr, "usage: %s <sample.txt>\n", argv[0]);
    return 2;
  }

  test_recovers_after_gt_in_data();
  test_recovers_after_unclosed_tag();
  test_recovers_after_overlong_tag();
  test_crlf_inside_tag();
  test_rate_label_truncated();
  test_price_cluster_timestamp();
  test_invalid_values_drop_metric();
  test_missing_fields_drop_metric();
  test_demand_is_signed();
  test_bool_values();
  test_max_values_accepted();
  test_channel_is_decimal();
  test_unterminated_root_does_not_leak();
  test_murmur3();
  test_unknown_tag_ignored();
  test_hash_collision_ignored();
  test_slash_in_tags();
  test_whitespace();
  test_null_callbacks(argv[1]);
  test_connection_status();
  test_sample_file(argv[1]);

  if (failures) {
    fprintf(stderr, "%d check(s) failed\n", failures);
    return 1;
  }

  fprintf(stderr, "All tests passed\n");
  return 0;
}
