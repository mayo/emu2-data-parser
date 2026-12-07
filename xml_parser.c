#include <ctype.h>
#include "xml_parser.h"

void xml_parser_init(XmlParser *xml_parser, XmlTagHandler handle_tag_cb, XmlDataHandler handle_data_cb, XmlErrorHandler handle_error_cb, void *handler_userdata) {
  xml_parser->state = XML_STATE_Initialized;
  xml_parser->current_token_len = 0;
  xml_parser->is_terminating_tag = 0;
  xml_parser->tag_handler_cb = handle_tag_cb;
  xml_parser->data_handler_cb = handle_data_cb;
  xml_parser->error_handler_cb = handle_error_cb;
  xml_parser->handler_userdata = handler_userdata;
}

// Returns 0 if the token is full. One byte is always kept free for the '\0'.
static int add_to_token(XmlParser *xml_parser, char c) {
  if (xml_parser->current_token_len >= sizeof(xml_parser->current_token) - 1) {
    return 0;
  }

  xml_parser->current_token[xml_parser->current_token_len++] = c;
  return 1;
}

static void reset_token(XmlParser *xml_parser) {
  xml_parser->current_token_len = 0;
  xml_parser->is_terminating_tag = 0;
}

static void xml_parser_to_ParseTag(XmlParser *xml_parser) {
  reset_token(xml_parser);
  xml_parser->state = XML_STATE_ParseTag;
}

// Malformed input (e.g. bytes dropped on the serial line). Drop the partial
// token, let the handler reset its own state, and resync on the next '<'.
static void xml_parser_error(XmlParser *xml_parser) {
  reset_token(xml_parser);
  xml_parser->state = XML_STATE_FindStartOfTag;

  if (xml_parser->error_handler_cb != NULL) {
    xml_parser->error_handler_cb(xml_parser->handler_userdata);
  }
}

void xml_parser_process(XmlParser *xml_parser, const char *buffer, size_t len) {
  for (const char *end = buffer + len; buffer < end; buffer++) {
    unsigned char c = (unsigned char)*buffer;

    // Ignore control characters. The EMU-2 output contains CR/LF, sometimes in
    // the middle of a tag name. Note iscntrl() returns any nonzero value for
    // true (newlib returns 0x20), so don't compare against 1.
    if (iscntrl(c)) {
      continue;
    }

    switch (xml_parser->state) {
      case XML_STATE_Initialized:
      case XML_STATE_FindStartOfTag:
        if (c == '<') {
          xml_parser_to_ParseTag(xml_parser);
        } else {
          xml_parser->state = XML_STATE_FindStartOfTag;
        }
        break;

      case XML_STATE_ParseTag:
        if (c == '<') {
          // Previous tag never closed; it's corrupt. Start over with this one.
          xml_parser_error(xml_parser);
          xml_parser_to_ParseTag(xml_parser);
          break;
        }

        if (c == '/') {
          xml_parser->is_terminating_tag = 1;
          break;
        }

        if (c == '>') {
          xml_parser->state = XML_STATE_EndOfTag;

          //TODO: need to handle empty tag - should not trigger callback

          xml_parser->current_token[xml_parser->current_token_len] = '\0';
          if (xml_parser->tag_handler_cb != NULL) {
            xml_parser->tag_handler_cb(xml_parser->current_token, xml_parser->is_terminating_tag, xml_parser->handler_userdata);
          }
          reset_token(xml_parser);
          break;
        }

        if (!add_to_token(xml_parser, c)) {
          xml_parser_error(xml_parser);
        }
        break;

      case XML_STATE_EndOfTag:
        //New tag starting
        if (c == '<') {
          xml_parser_to_ParseTag(xml_parser);
          break;
        }

        //Ignore whitespace
        if (c == ' ') {
          break;
        }

        //Most likely data
        xml_parser->state = XML_STATE_ParseData;
        if (!add_to_token(xml_parser, c)) {
          xml_parser_error(xml_parser);
        }
        break;

      case XML_STATE_ParseData:
        if (c == '<') {
          xml_parser->current_token[xml_parser->current_token_len] = '\0';
          if (xml_parser->data_handler_cb != NULL) {
            xml_parser->data_handler_cb(xml_parser->current_token, xml_parser->handler_userdata);
          }
          xml_parser_to_ParseTag(xml_parser);
          break;
        }

        if (c == '>') {
          // '>' inside data: the opening '<' of a tag was lost.
          xml_parser_error(xml_parser);
          break;
        }

        if (!add_to_token(xml_parser, c)) {
          xml_parser_error(xml_parser);
        }
        break;
    }
  }
}
