## Contexts and Directives to support
http, server, events, upstream

## Conceptual features
context, directives, comments (anything and everything after # character)
signals/command line flags for hot-reloading, stopping, starting servers


## Rules for writing the config
- Check src/config/registry.hpp for the defined directives and nexted contexts
- For the server directive of the upstream context you need to specify the weight, port, max_fails, fail_timeout
separately using the notation name=val
- every attribute must end with a semicolon
- comments are made by prefixing any line or text by a pound sign (#) as everything in that line after that is ignored