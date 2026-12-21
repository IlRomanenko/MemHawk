FROM grafana/grafana:13.3.3-slim AS base_image

ARG HTTP_PROXY
ARG HTTPS_PROXY

RUN grafana cli plugins install grafana-clickhouse-datasource && \
    grafana cli plugins install williamvenner-timepickerbuttons-panel && \
    grafana cli plugins install volkovlabs-variable-panel && \
    grafana cli plugins install grafana-postgresql-datasource

FROM mikefarah/yq:4.54.3 AS dashboards

COPY dashboards/profiling.yaml /tmp/profiling.yaml
RUN yq -o=json '.' /tmp/profiling.yaml > /tmp/profiling.json


FROM base_image
# copy rebuilt dashboards
COPY --from=dashboards /tmp/profiling.json /etc/memhawk/dashboards/
