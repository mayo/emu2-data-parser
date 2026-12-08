#include <stdio.h>
#include <stdlib.h>
#include <inttypes.h>
#include "xml_parser.h"
#include "emu2_parser.h"

// Example use of the emu2_parser that reads stdin, and pretty prints the parsed data.

static void handle_tag(const char *tag, int is_terminating, void *userdata) {
  Emu2Parser *emu2_parser = (Emu2Parser *)userdata;
  // uint32_t hash = murmur3_32(tag, strlen(tag), 42);
  // printf("Tag: %s, hash: %08x, end: %d\n", tag, hash, is_terminating);

  emu2_parser_process_tag(emu2_parser, tag, is_terminating);
}

static void handle_data(const char *data, void *userdata) {
  Emu2Parser *emu2_parser = (Emu2Parser *)userdata;

  // printf("Data: %s\n", data);
  emu2_parser_process_data(emu2_parser, data);
}

static void handle_xml_error(void *userdata) {
  Emu2Parser *emu2_parser = (Emu2Parser *)userdata;

  emu2_parser_reset(emu2_parser);
}

static void handle_metric(const Emu2Metric *metric, void *userdata) {
    (void)userdata;

    printf("Metric:\n  meter_mac_id = 0x%016" PRIx64 "\n  device_mac_id = 0x%016" PRIx64 "\n  type = 0x%08" PRIx32 "\n", metric->meter_mac_id,  metric->device_mac_id, metric->tag);
     switch (metric->tag) {
      case EMU2_METRIC_InstantaneousDemand:
        printf("InstantaneousDemand:\n  demand = %" PRId32 "\n  multiplier = %" PRIu32 "\n  divisor = %" PRIu32 "\n  digits_left = %u\n  digits_right = %u\n  suppress_leading_zero = %d\n",
          metric->instantaneous_demand.demand,
          metric->instantaneous_demand.multiplier,
          metric->instantaneous_demand.divisor,
          metric->instantaneous_demand.digits_left,
          metric->instantaneous_demand.digits_right,
          metric->instantaneous_demand.suppress_leading_zero);
        break;

      case EMU2_METRIC_CurrentSummationDelivered:
        printf("CurrentSummationDelivered:\n  summation_delivered = %" PRIu64 "\n  summation_received = %" PRIu64 "\n  multiplier = %" PRIu32 "\n  divisor = %" PRIu32 "\n  digits_left = %u\n  digits_right = %u\n  suppress_leading_zero = %d\n",
          metric->current_summation_delivered.summation_delivered,
          metric->current_summation_delivered.summation_received,
          metric->current_summation_delivered.multiplier,
          metric->current_summation_delivered.divisor,
          metric->current_summation_delivered.digits_left,
          metric->current_summation_delivered.digits_right,
          metric->current_summation_delivered.suppress_leading_zero);
        break;

      case EMU2_METRIC_PriceCluster:
        printf("PriceCluster:\n  price = %" PRIu32 "\n  trailing_digits = %u\n  currency = %u\n  tier = %u\n  start_time = %" PRIu32 "\n  duration = %u\n  rate_label = %s\n",
          metric->price_cluster.price,
          metric->price_cluster.trailing_digits,
          metric->price_cluster.currency,
          metric->price_cluster.tier,
          metric->price_cluster.start_time,
          metric->price_cluster.duration,
          metric->price_cluster.rate_label);
        break;

      case EMU2_METRIC_ConnectionStatus:
        printf("ConnectionStatus:\n  status = %d\n  link_strength = %u\n  channel = %u\n  short_addr = 0x%04x\n  ext_pan_id = 0x%016" PRIx64 "\n",
          metric->connection_status.status,
          metric->connection_status.link_strength,
          metric->connection_status.channel,
          metric->connection_status.short_addr,
          metric->connection_status.ext_pan_id);
        break;
    }
}

int main(void) {
  static XmlParser xml_parser;
  static Emu2Parser emu2_parser;
  
  emu2_parser_init(&emu2_parser, handle_metric, NULL, NULL);
  xml_parser_init(&xml_parser, handle_tag, handle_data, handle_xml_error, &emu2_parser);

  char buffer[10];
  size_t num_read;

  do {
    num_read = fread(buffer, sizeof(char), sizeof(buffer), stdin);
    xml_parser_process(&xml_parser, buffer, num_read);

  } while(num_read > 0);

  return EXIT_SUCCESS;
}
