{{/*
The NF's config: the generated files/smsrouter.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "smsrouter.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/smsrouter.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
