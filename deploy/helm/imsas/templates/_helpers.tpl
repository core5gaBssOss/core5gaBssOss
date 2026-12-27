{{/*
The NF's config: the generated files/imsas.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "imsas.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/imsas.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
