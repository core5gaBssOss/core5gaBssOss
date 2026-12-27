{{/*
The NF's config: the generated files/ees.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "ees.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/ees.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
