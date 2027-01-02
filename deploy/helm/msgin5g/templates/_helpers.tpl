{{/*
The NF's config: the generated files/msgin5g.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "msgin5g.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/msgin5g.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
